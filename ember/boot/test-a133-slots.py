#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Run the A133 slot selector on a model of the U-Boot simple parser."""

import importlib.util
import os
from pathlib import Path
import re
import sys
import subprocess
import tempfile
import time
import unittest

BOOT = Path(__file__).resolve().parent
IMAGE = BOOT.parent / 'image'


def builder():
    """The image builder. It makes the script that the board runs."""
    sys.path.insert(0, str(IMAGE))
    spec = importlib.util.spec_from_file_location('provision', IMAGE / 'provision-ffs-image.py')
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


MARKER = 0x43300000
WDT_MODE = 0x030090b8


class Stop(Exception):
    """The machine left the script: kernel entry or reset."""


class Machine:
    """The simple parser of the vendor U-Boot.

    ";" splits outside quotes. "run" stops at a failure. "source" stops
    after the first line that fails. There are no comments.
    """

    def __init__(self, files, fault='', fdt_space=True):
        self.files = dict(files)
        self.fault = fault
        self.fdt_space = fdt_space
        self.env = {'fdtcontroladdr': '5f7a0690'}
        self.memory = {}
        self.loaded = {}
        self.marks = set()
        self.fdt = None
        self.outcome = 'return'
        self.writes = 0

    def split(self, line):
        parts, current, quoted = [], '', False
        for char in line:
            if char == "'":
                quoted = not quoted
            if char == ';' and not quoted:
                parts.append(current)
                current = ''
            else:
                current += char
        return parts + [current]

    def words(self, command):
        # Macros expand first, outside single quotes. The quotes go away.
        # Words split after that, so a quoted value can give several words.
        parts = command.split("'")
        for index in range(0, len(parts), 2):
            parts[index] = re.sub(r'\$\{(\w+)\}', lambda m: self.env.get(m[1], ''), parts[index])
        return ''.join(parts).split()

    def line(self, line):
        status = True
        for command in self.split(line):
            words = self.words(command)
            if words:
                status = self.command(words) and status
        return status

    def source(self, text):
        try:
            for line in text.splitlines():
                if line and not self.line(line):
                    break
        except Stop:
            pass
        return self

    def value(self, word, size, text=False):
        if word.startswith('*'):
            address = int(word[1:], 16)
            return self.memory.get(address, 0) & ((1 << (8 * size)) - 1)
        return word if text else int(word, 16)

    def command(self, words):
        name, args = words[0], words[1:]
        if name == 'setenv':
            if len(args) == 1:
                return self.env.pop(args[0], None) is not None
            else:
                self.env[args[0]] = ' '.join(args[1:])
            return True
        if name == 'run':
            for variable in args:
                if variable not in self.env:
                    raise AssertionError(f'undefined variable: {variable}')
                if not self.line(self.env[variable]):
                    return False
            return True
        if name.startswith('itest.'):
            kind = name[6:]
            size = {'b': 1, 'l': 4}.get(kind)
            if len(args) != 3:
                return False
            left = self.value(args[0], size or 4, text=kind == 's')
            right = self.value(args[2], size or 4, text=kind == 's')
            return {'==': left == right, '!=': left != right, '<': kind != 's' and left < right}[args[1]]
        if name.startswith('mw.'):
            address, data = int(args[0], 16), int(args[1], 16)
            if not (self.fault == 'watchdog' and address == WDT_MODE):
                self.memory[address] = data
            return True
        if name == 'fatload':
            assert args[:2] == ['sunxi_flash', '0:7'], args
            address, path = int(args[2], 16), args[3]
            data = self.files.get(path)
            if data is None or (self.fault == 'read' and self.writes and path == 'osnext.dat'):
                return False
            self.loaded[address] = path
            self.env['filesize'] = format(len(data), 'x')
            if address == MARKER:
                self.memory[address] = data[0]
            return True
        if name == 'fatwrite':
            assert args[3] in ('osnext.dat', 'attempts.dat') and args[4] == '1', args
            if self.fault == 'write':
                return False
            self.writes += 1
            if self.fault != 'ignored':
                self.files[args[3]] = bytes([self.memory[int(args[2], 16)]])
            return True
        if name == 'fdt':
            if args[0] == 'addr':
                self.fdt = int(args[1], 16)
                return True
            if args[0] == 'resize':
                return True
            assert args[:2] == ['set', '/chosen'], args
            if self.fdt != 0x47000800 and not self.fdt_space:
                return False
            self.marks.add(self.fdt)
            return True
        if name == 'reset':
            self.outcome = 'reset'
            raise Stop
        if name == 'bootm':
            assert args == ['45000000'], args
            self.outcome = 'boot'
            raise Stop
        raise AssertionError(f'command the vendor U-Boot lacks or the model omits: {name}')


def source_text():
    text = (BOOT / 'a133-slots.cmd').read_text()
    for token, value in [('MARKER_ADDRESS', f'0x{MARKER:08x}'), ('ESP', 'sunxi_flash 0:7'),
                         ('ROOT_A', 'UDISK'), ('ROOT_B', 'ember-root-b')]:
        text = text.replace(f'@{token}@', value)
    assert not re.search(r'@[A-Z_]+@', text)
    return text


def script():
    return builder().uboot_script(source_text())


def files(good=b'A', back=b'A', requested=b'-', **extra):
    result = {'osgood.dat': good, 'osback.dat': back, 'osnext.dat': requested,
              'a133-boot.hdr': b'h' * 2048, 'netbsd.img': b'a' * 100,
              'os-b/netbsd.img': b'b' * 100, 'vendor.dtb': b'd' * 100}
    result.update(extra)
    return {name: data for name, data in result.items() if data is not None}


def boot(state, **options):
    return Machine(state, **options).source(script())


class SlotTests(unittest.TestCase):
    def test_only_the_last_line_can_fail(self):
        *head, last = script().splitlines()
        for line in head:
            words = Machine({}).words(line)
            self.assertEqual(words[0], 'setenv', line)
            self.assertGreaterEqual(len(words), 3, line)
        self.assertTrue(last.startswith('run '))

    def test_comment_line_is_a_command(self):
        with self.assertRaisesRegex(AssertionError, '#'):
            Machine(files()).source(source_text())

    def test_source_stops_after_a_failed_line(self):
        machine = Machine({}).source("setenv x itest.s a == b\nrun x\nsetenv after yes\n")
        self.assertNotIn('after', machine.env)

    def check(self, machine, slot, trial=False):
        root = {'A': 'UDISK', 'B': 'ember-root-b'}[slot]
        kernel = {'A': 'netbsd.img', 'B': 'os-b/netbsd.img'}[slot]
        self.assertEqual(machine.outcome, 'boot')
        self.assertEqual(machine.env['bootargs'], f'root=NAME={root}')
        self.assertEqual(machine.loaded[0x45000800], kernel)
        self.assertEqual(machine.loaded[0x47000800], 'vendor.dtb')
        self.assertEqual(0x47000800 in machine.marks, trial)
        self.assertEqual(machine.memory.get(WDT_MODE) == 0xb1, trial)

    def test_good_slot(self):
        self.check(boot(files()), 'A')
        self.check(boot(files(good=b'B')), 'B')

    def test_backup_marker(self):
        self.check(boot(files(good=None, back=b'B')), 'B')
        self.check(boot(files(good=b'AA', back=b'B')), 'B')

    def test_no_marker_returns_to_factory_boot(self):
        self.assertEqual(boot(files(good=None, back=None)).outcome, 'return')

    def test_trial_runs_once(self):
        machine = boot(files(requested=b'B'))
        self.check(machine, 'B', trial=True)
        self.assertEqual(machine.files['osnext.dat'], b'-')
        self.check(boot(machine.files), 'A')

    def test_trial_of_the_good_slot_is_ignored(self):
        self.check(boot(files(requested=b'A')), 'A')

    def test_unconsumed_request_boots_the_good_slot(self):
        for fault in ('write', 'ignored', 'read'):
            with self.subTest(fault=fault):
                self.check(boot(files(requested=b'B'), fault=fault), 'A')

    def test_trial_without_watchdog_resets(self):
        self.assertEqual(boot(files(requested=b'B'), fault='watchdog').outcome, 'reset')

    def test_control_tree_without_space_keeps_the_trial(self):
        self.check(boot(files(requested=b'B'), fdt_space=False), 'B', trial=True)

    def test_broken_trial_resets(self):
        for name in ('os-b/netbsd.img', 'vendor.dtb', 'a133-boot.hdr'):
            with self.subTest(name=name):
                machine = boot(files(requested=b'B', **{name: None}))
                self.assertEqual(machine.outcome, 'reset')
        large = files(requested=b'B', **{'os-b/netbsd.img': b'b' * 0x2000000})
        self.assertEqual(boot(large).outcome, 'reset')

    def test_broken_good_slot_returns_to_factory_boot(self):
        self.assertEqual(boot(files(**{'netbsd.img': None})).outcome, 'return')

    def watched(self, machine):
        self.assertEqual(machine.memory.get(WDT_MODE), 0xb1)
        self.assertIn(0x47000800, machine.marks)

    def test_counted_boot_is_watched(self):
        state = files(good=b'B', back=b'B', **{'attempts.dat': b'0'})
        for count in (b'1', b'2', b'3'):
            machine = boot(state)
            self.assertEqual(machine.outcome, 'boot')
            self.assertEqual(machine.loaded[0x45000800], 'os-b/netbsd.img')
            self.assertEqual(machine.files['attempts.dat'], count)
            self.watched(machine)
            state = machine.files

    def test_fourth_boot_returns_to_factory_boot(self):
        machine = boot(files(good=b'B', back=b'B', **{'attempts.dat': b'3'}))
        self.assertEqual(machine.outcome, 'return')
        self.assertEqual(machine.files['attempts.dat'], b'4')
        self.assertNotIn(WDT_MODE, machine.memory)

    def test_each_fourth_boot_tries_the_good_slot_again(self):
        state = files(good=b'B', back=b'B', **{'attempts.dat': b'3'})
        for turn in range(2):
            for count in (b'4', b'5', b'6'):
                with self.subTest(turn=turn, count=count):
                    machine = boot(state)
                    self.assertEqual(machine.outcome, 'return')
                    self.assertEqual(machine.files['attempts.dat'], count)
                    self.assertNotIn(WDT_MODE, machine.memory)
                    state = machine.files
            machine = boot(state)
            self.assertEqual(machine.loaded[0x45000800], 'os-b/netbsd.img')
            self.assertEqual(machine.files['attempts.dat'], b'3')
            self.watched(machine)
            state = machine.files

    def test_retry_without_a_count_write_is_unwatched(self):
        machine = boot(files(good=b'B', back=b'B', **{'attempts.dat': b'6'}), fault='write')
        self.check(machine, 'B')

    def test_fourth_boot_takes_a_different_backup_slot(self):
        machine = boot(files(good=b'B', back=b'A', **{'attempts.dat': b'3'}))
        self.assertEqual(machine.outcome, 'boot')
        self.assertEqual(machine.loaded[0x45000800], 'netbsd.img')
        self.assertEqual(machine.files['attempts.dat'], b'4')
        self.assertNotIn(WDT_MODE, machine.memory)

    def test_hand_written_zero_counts_from_zero(self):
        machine = boot(files(**{'attempts.dat': b'0\n'}))
        self.assertEqual(machine.files['attempts.dat'], b'1')
        self.watched(machine)

    def test_trial_is_not_counted(self):
        machine = boot(files(requested=b'B', **{'attempts.dat': b'1'}))
        self.check(machine, 'B', trial=True)
        self.assertEqual(machine.files['attempts.dat'], b'1')

    def test_failed_count_write_boots_unwatched(self):
        machine = boot(files(**{'attempts.dat': b'0'}), fault='write')
        self.check(machine, 'A')

    def test_counted_boot_without_the_mark_stops_the_timer(self):
        class NoMark(Machine):
            def command(self, words):
                if words[0] == 'fdt' and words[1] == 'set':
                    return False
                return super().command(words)

        machine = NoMark(files(**{'attempts.dat': b'0'})).source(script())
        self.assertEqual(machine.outcome, 'boot')
        self.assertEqual(machine.memory[WDT_MODE], 0xb0)

    def test_broken_counted_slot_returns_to_factory_boot(self):
        machine = boot(files(**{'attempts.dat': b'0', 'netbsd.img': None}))
        self.assertEqual(machine.outcome, 'return')
        self.assertEqual(machine.files['attempts.dat'], b'1')


class HealthTests(unittest.TestCase):
    def run_health(self, status, count=b'2', settings='', rounds=12,
                   sysctl='echo 0', arm=':', stop=None, heartbeat=None,
                 timer='sunxiwdt0', seen=False, entry='a133_boot_health_watch 0',
                 disarm_at=0, beats=False):
        """Run the health script. The timer and the GPU node are mocks.

        The feed has no end, so the test ends it: "stop" names the signal that
        the shell gets after "rounds" rounds. No signal name means SIGKILL,
        which models a reset.
        """
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / 'log').write_text('first frame\n')
            (root / 'attempts.dat').write_bytes(count)
            # The mock keeps the armed state, as "wdogctl" lists it.
            listed = (f'printf "\\t{timer}, 16 second period"; '
                      f'[ -f {root}/armed ] && printf " [armed, external tickle]"; echo')
            tick = ''
            if disarm_at:
                tick = (f'[ $(grep -c -e "^-t" {root}/calls) -eq {disarm_at} ] && '
                        f'rm -f {root}/armed')
            mocks = {'wdogctl': f'if [ $# -eq 0 ]; then {listed}; exit 0; fi\n'
                                f'echo "$*" >> {root}/calls\n'
                                f'case $1 in\n'
                                f'-d) rm -f {root}/armed ;;\n'
                                f'-e) {arm}; : > {root}/armed ;;\n'
                                f'-t) {tick or ":"} ;;\n'
                                f'esac\n'
                                f'exit 0',
                     'sysctl': sysctl}
            if seen:
                (root / 'seen').write_text('')
            if status is not None:
                mocks['slot'] = status
            for name, body in mocks.items():
                (root / name).write_text(f'#!/bin/sh\n{body}\n')
                (root / name).chmod(0o755)
            if heartbeat is not None:
                (root / 'alive').write_text('')
                changed = time.time() - heartbeat
                os.utime(root / 'alive', (changed, changed))
            rc = (Path(__file__).parent / 'a133-boot-health.rc').read_text()
            rc = rc.split('load_rc_config "$name"')[0].replace('. /etc/rc.subr\n', '')
            signal = stop or 'KILL'
            common = (f'a133_boot_health_log={root}/log\n'
                      "a133_boot_health_pattern='first frame'\n"
                      f'a133_boot_health_count={root}/attempts.dat\n'
                      f'a133_boot_health_slot={root}/slot\n'
                      f'a133_boot_health_wdogctl={root}/wdogctl\n'
                      f'a133_boot_health_sysctl={root}/sysctl\n'
                      f'a133_boot_health_probe={root}/probe\n'
                      f'a133_boot_health_alive={root}/alive\n'
                      f'a133_boot_health_seen={root}/seen\n'
                      'round=0\n'
                      'sleep() {\n'
                      '    round=$((round + 1))\n'
                      f'    [ $round -gt {rounds} ] && kill -{signal} $$\n'
                      + (f'    touch -mt 202001010000.$(printf %02d $round) {root}/alive\n'
                         if beats else '') +
                      '    command sleep 0.2\n'
                      '}\n')
            subprocess.run(['sh', '-c', rc + common + settings +
                            f'{entry}\n'], timeout=60)
            calls = (root / 'calls').read_text() if (root / 'calls').exists() else ''
            return (root / 'attempts.dat').read_bytes(), calls.splitlines()

    def status(self, running, confirmed):
        line = f'{{"running":"{running}","confirmed":"{confirmed}","next":null,"trial":true}}'
        return f"echo '{line}'"

    ARM = ['-d', '-e -p 16 sunxiwdt0']

    def ticks(self, calls):
        self.assertEqual(calls[:2], self.ARM)
        self.assertEqual(set(calls[2:]) - {'-t'}, set())
        return len(calls) - 2

    def test_confirmed_slot_arms_the_timer_and_feeds_it(self):
        for slot in 'AB':
            count, calls = self.run_health(self.status(slot, slot), rounds=4)
            self.assertEqual(self.ticks(calls), 4)
            self.assertEqual(count, b'2')

    def test_stable_system_clears_the_count(self):
        count, calls = self.run_health(self.status('A', 'A'),
                                       settings='a133_boot_health_stable=3\n')
        self.assertEqual(count, b'0')
        self.assertEqual(self.ticks(calls), 12)

    def test_reset_before_that_keeps_the_count(self):
        count, _ = self.run_health(self.status('A', 'A'), rounds=3)
        self.assertEqual(count, b'2')

    def test_clean_reboot_clears_the_count_and_feeds_once_more(self):
        count, calls = self.run_health(self.status('A', 'A'), rounds=4, stop='TERM',
                                       settings='a133_boot_health_clean=2\n')
        self.assertEqual(count, b'0')
        self.assertEqual(self.ticks(calls), 5)

    def test_early_reboot_keeps_the_count(self):
        count, calls = self.run_health(self.status('A', 'A'), rounds=3, stop='TERM')
        self.assertEqual(count, b'2')
        self.assertEqual(self.ticks(calls), 4)

    def test_confirmation_after_a_trial_arms_the_timer(self):
        with tempfile.TemporaryDirectory() as directory:
            looks = Path(directory) / 'looks'
            status = (f'echo x >> {looks}; n=$(wc -l < {looks}); '
                      'c=A; [ $n -gt 2 ] && c=B; '
                      'echo "{\\"running\\":\\"B\\",\\"confirmed\\":\\"$c\\"}"')
            _, calls = self.run_health(status, rounds=6)
        self.assertEqual(self.ticks(calls), 4)

    def test_unreadable_slot_state_is_logged_once_and_keeps_the_boot_timer(self):
        with tempfile.TemporaryDirectory() as directory:
            alerts = Path(directory) / 'alerts'
            count, calls = self.run_health(
                'echo "ambiguous or non-FFS slot A" >&2; exit 1', rounds=4,
                settings=f'logger() {{ echo "$*" >> {alerts}; }}\n')
            lines = alerts.read_text().splitlines()
        self.assertEqual((calls, count), ([], b'2'))
        self.assertEqual(len(lines), 1)
        self.assertIn('non-FFS slot A', lines[0])

    def test_disarmed_timer_is_armed_again(self):
        _, calls = self.run_health(self.status('A', 'A'), rounds=5, disarm_at=2)
        self.assertEqual(calls, self.ARM + ['-t', '-t'] + self.ARM + ['-t', '-t', '-t'])

    def test_rc_output_pipe_is_left(self):
        # Under /etc/rc, rc.subr replaces printf with one that writes to fd 9.
        script = ('exec 9>&1; _rc_pid=1; _rc_postprocessor_fd=9\n'
                  'printf() { command printf "$@"; command printf LEAK >&9; }\n')
        count, _ = self.run_health(
            self.status('A', 'A'),
            settings='a133_boot_health_stable=3\n' + script +
                     'trap \'[ -z "$_rc_pid$_rc_postprocessor_fd" ] || exit 9\' EXIT\n')
        self.assertEqual(count, b'0')

    def test_start_after_stop_needs_no_new_line(self):
        _, calls = self.run_health(self.status('A', 'A'), rounds=2, seen=True,
                                   entry='a133_boot_health_watch 9')
        self.assertEqual(self.ticks(calls), 2)

    def test_bad_period_falls_back(self):
        _, calls = self.run_health(self.status('A', 'A'), rounds=2,
                                   arm='[ "$3" = 16 ] || exit 1',
                                   settings='a133_boot_health_period=600\n')
        self.assertEqual(calls[:3], ['-d', '-e -p 600 sunxiwdt0', '-e -p 16 sunxiwdt0'])

    def test_absent_timer_leaves_the_boot_timer(self):
        self.assertEqual(self.run_health(self.status('A', 'A'), timer='otherwdt0'),
                         (b'2', []))

    def assert_feed_stops(self, **options):
        options.setdefault('settings', '')
        options['settings'] += 'a133_boot_health_misses=3\n'
        options['settings'] += 'a133_boot_health_stable=3\n'
        count, calls = self.run_health(self.status('A', 'A'), **options)
        self.assertEqual(self.ticks(calls), 2)
        self.assertEqual(count, b'2')

    def test_dead_gpu_stops_the_feed(self):
        self.assert_feed_stops(sysctl='echo 1')

    def test_failed_write_stops_the_feed(self):
        self.assert_feed_stops(settings='a133_boot_health_probe=/nonexistent/probe\n')

    def test_hung_check_stops_the_feed(self):
        self.assert_feed_stops(
            settings='a133_boot_health_check() { command sleep 4; }\n')

    def test_still_heartbeat_stops_the_feed(self):
        count, calls = self.run_health(
            self.status('A', 'A'), heartbeat=0,
            settings='a133_boot_health_alive_age=4\na133_boot_health_misses=3\n'
                     'a133_boot_health_stable=3\n')
        self.assertEqual((self.ticks(calls), count), (4, b'2'))

    def test_changing_heartbeat_keeps_the_feed(self):
        # An old time stamp is good while it changes: the clock can jump.
        _, calls = self.run_health(
            self.status('A', 'A'), heartbeat=600, beats=True, rounds=6,
            settings='a133_boot_health_alive_age=4\na133_boot_health_misses=3\n')
        self.assertEqual(self.ticks(calls), 6)

    def test_fault_that_ends_resumes_the_feed(self):
        with tempfile.TemporaryDirectory() as directory:
            seen = Path(directory) / 'seen'
            body = f'echo x >> {seen}; [ $(wc -l < {seen}) -le 2 ] && echo 1 || echo 0'
            _, calls = self.run_health(self.status('A', 'A'), sysctl=body, rounds=8,
                                       settings='a133_boot_health_misses=4\n')
        self.assertEqual(self.ticks(calls), 8)

    def test_no_new_timer_means_no_feed(self):
        count, calls = self.run_health(self.status('A', 'A'), arm='exit 1')
        self.assertEqual((count, calls), (b'2', self.ARM + self.ARM[1:]))

    def test_trial_keeps_the_timer_and_the_count(self):
        for running, confirmed in ('AB', 'BA'):
            self.assertEqual(self.run_health(self.status(running, confirmed)), (b'2', []))

    def test_unknown_state_keeps_the_timer(self):
        self.assertEqual(self.run_health('exit 1'), (b'2', []))

    def test_system_without_slot_tool_arms_the_timer(self):
        _, calls = self.run_health(None, rounds=2)
        self.assertEqual(self.ticks(calls), 2)


if __name__ == '__main__':
    unittest.main()
