#!/usr/bin/env python3
"""Verify automatic and explicit Control Limit launch admission."""
from contextlib import redirect_stderr
from io import StringIO
from pathlib import Path
from tempfile import TemporaryDirectory
import subprocess
import sys
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]/'tools'))
import control_limit_launch as launch

RESIDENT = dict(resident_world=True, native_draw=True, native_render=True,
                glyph_backend_mode='takeover', glyph_capture=False)


class ControlLimitLaunchTest(unittest.TestCase):
    def test_selection_and_unsupported_profile(self):
        self.assertEqual(launch.selection({}), '0')
        auto = {launch.SELECTION: 'auto'}
        forced = {launch.SELECTION: '1'}
        self.assertEqual(launch.stage(Path('/unused'), {}, auto), {})
        with self.assertRaises(ValueError):
            launch.stage(Path('/unused'), {}, forced)
        with patch.object(launch, 'supported_host', return_value=False):
            self.assertEqual(launch.stage(Path('/unused'), RESIDENT, auto), {})
        with self.assertRaises(ValueError):
            launch.selection({launch.SELECTION: 'yes'})

    def test_optional_build_failure_and_forced_failure(self):
        error = subprocess.CalledProcessError(2, 'cmake')
        with patch.object(launch, 'supported_host', return_value=True), \
             patch.object(launch.subprocess, 'run', side_effect=error), redirect_stderr(StringIO()) as log:
            self.assertEqual(launch.stage(Path('/unused'), RESIDENT, {launch.SELECTION: 'auto'}), {})
            self.assertIn('staging failed', log.getvalue())
            with self.assertRaises(subprocess.CalledProcessError):
                launch.stage(Path('/unused'), RESIDENT, {launch.SELECTION: '1'})

    def test_automatic_startup_failure_with_staged_policy(self):
        with TemporaryDirectory() as directory, patch.object(launch, 'supported_host', return_value=True):
            root = Path(directory)
            worker = root/launch.WORKER
            worker.write_text('#!/bin/sh\nexit 7\n')
            worker.chmod(0o700)
            (root/launch.BITMAP).write_bytes(b'fixture')
            installed = root/'game/Bitmaps/Control Limit.bmp'
            installed.parent.mkdir(parents=True)
            installed.write_bytes(b'fixture')
            stage = dict(RESIDENT, control_limit_host={name: launch.digest(root/name)
                                                        for name in (launch.WORKER, launch.BITMAP)})
            env = {launch.SELECTION: 'auto', launch.READY_ENV: '1',
                   launch.CHANNEL_ENV: 'untrusted', launch.AUTOMATIC_ENV: '1'}
            with redirect_stderr(StringIO()) as log, launch.supervise(root, stage, env):
                self.assertNotIn(launch.READY_ENV, env)
                launch.authorize(root, stage, env)
                self.assertEqual(env, {launch.SELECTION: 'auto'})
            self.assertIn('startup failed', log.getvalue())
            forced = {launch.SELECTION: '1'}
            with self.assertRaises(OSError):
                with launch.supervise(root, stage, forced):
                    self.fail('A stale channel was admitted')

    def test_authorizer_drops_invalid_channel_and_body_errors_propagate(self):
        env = {launch.SELECTION: 'auto', launch.READY_ENV: '1', launch.CHANNEL_ENV: 'stale'}
        with patch.object(launch, 'validate', return_value=True), redirect_stderr(StringIO()) as log:
            launch.authorize(Path('/missing'), RESIDENT, env)
        self.assertEqual(env, {launch.SELECTION: 'auto'})
        self.assertIn('authorization failed', log.getvalue())
        with self.assertRaisesRegex(ValueError, 'game failed'):
            with launch.supervise(Path('/unused'), {}, {launch.SELECTION: 'auto'}):
                raise ValueError('game failed')

    def test_changed_installed_bitmap_refuses_worker_authorization(self):
        with TemporaryDirectory() as directory, patch.object(launch, 'supported_host', return_value=True):
            root = Path(directory)
            (root/launch.WORKER).write_bytes(b'worker')
            (root/launch.BITMAP).write_bytes(b'original')
            installed = root/'game/Bitmaps/Control Limit.bmp'
            installed.parent.mkdir(parents=True)
            installed.write_bytes(b'edited')
            manifest = dict(RESIDENT, control_limit_host={name: launch.digest(root/name)
                                                           for name in (launch.WORKER, launch.BITMAP)})
            env = {launch.SELECTION: 'auto', launch.READY_ENV: '1'}
            with redirect_stderr(StringIO()) as log:
                launch.authorize(root, manifest, env)
            self.assertEqual(env, {launch.SELECTION: 'auto'})
            self.assertIn('installed artwork differs', log.getvalue())


if __name__ == '__main__':
    unittest.main()
