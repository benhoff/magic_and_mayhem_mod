#!/usr/bin/env python3
import hashlib
import importlib.util
from pathlib import Path
import sys
import tempfile
import unittest

ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/'tools'))
import palette_cache_launch as launch
spec=importlib.util.spec_from_file_location('load_profile',ROOT/'tools/profile-map-load.py')
profile=importlib.util.module_from_spec(spec);spec.loader.exec_module(profile)


class Launch(unittest.TestCase):
    def setUp(self):
        self.temp=tempfile.TemporaryDirectory();self.addCleanup(self.temp.cleanup)
        self.project=Path(self.temp.name);self.session=self.project/'session'
        (self.session/'game').mkdir(parents=True)
        self.dll=self.session/'game/MnmMenu.dll';self.dll.write_bytes(b'first adapter')
        self.meta=dict(origin='menu_action_bridge',native_draw=True,native_render=True,
                       dll_sha256=hashlib.sha256(self.dll.read_bytes()).hexdigest(),staged_sha256='2'*64)
        self.prefix=self.project/'working/prefix';self.prefix.mkdir(parents=True)
        self.env=dict(MNM_NATIVE_ONLY='1',WINEPREFIX=str(self.prefix),MNM_PALETTE_CACHE_FILE='stale',MNM_PALETTE_CACHE_ID='stale')

    def authorize(self):
        return launch.authorize(self.session,self.meta,self.env,project=self.project)

    def test_default_is_stable_across_owned_sessions_and_build_bound(self):
        self.assertTrue(self.authorize());first=dict(self.env)
        self.assertTrue(self.authorize());self.assertEqual(self.env,first)
        self.dll.write_bytes(b'next adapter');self.meta['dll_sha256']=hashlib.sha256(self.dll.read_bytes()).hexdigest()
        self.assertTrue(self.authorize());self.assertEqual(first['MNM_PALETTE_CACHE_FILE'],self.env['MNM_PALETTE_CACHE_FILE'])
        self.assertNotEqual(first['MNM_PALETTE_CACHE_ID'],self.env['MNM_PALETTE_CACHE_ID'])

    def test_memory_only_and_baseline_policies_strip_stale_authorization(self):
        for extra in [dict(MNM_PALETTE_CACHE_PERSIST='0'),dict(MNM_PALETTE_CACHE_BASELINE='1'),dict(MNM_NATIVE_ONLY='0')]:
            self.env=dict(MNM_NATIVE_ONLY='1',WINEPREFIX=str(self.prefix),MNM_PALETTE_CACHE_FILE='stale',MNM_PALETTE_CACHE_ID='stale')
            self.env.update(extra);self.assertFalse(self.authorize())
            self.assertNotIn('MNM_PALETTE_CACHE_FILE',self.env);self.assertNotIn('MNM_PALETTE_CACHE_ID',self.env)
        self.assertFalse((self.prefix/'.mnm-palette-cache').exists())

    def test_invalid_policy_and_changed_adapter_refuse(self):
        self.env['MNM_PALETTE_CACHE_PERSIST']='yes'
        with self.assertRaises(ValueError):self.authorize()
        del self.env['MNM_PALETTE_CACHE_PERSIST'];self.dll.write_bytes(b'changed')
        with self.assertRaises(ValueError):self.authorize()

    def test_executable_changes_invalidate_even_with_the_same_adapter(self):
        self.assertTrue(self.authorize());first=self.env['MNM_PALETTE_CACHE_ID']
        self.meta['staged_sha256']='3'*64;self.assertTrue(self.authorize())
        self.assertNotEqual(first,self.env['MNM_PALETTE_CACHE_ID'])
        self.meta['staged_sha256']='11'
        with self.assertRaises(ValueError):self.authorize()

    def test_foreign_launch_is_not_authorized(self):
        self.meta['origin']='menu_observation_only';self.assertFalse(self.authorize())

    def test_redirected_cache_is_optional_and_never_overwritten(self):
        self.assertTrue(self.authorize());target=self.prefix/'.mnm-palette-cache/tables-v1.bin'
        victim=self.project/'keep';victim.write_bytes(b'unique');target.symlink_to(victim)
        self.assertFalse(self.authorize());self.assertEqual(victim.read_bytes(),b'unique')

    def test_foreign_and_redirected_prefixes_are_optional(self):
        self.env['WINEPREFIX']=str(self.session);self.assertFalse(self.authorize())
        alias=self.project/'working/alias';alias.symlink_to(self.prefix,target_is_directory=True)
        self.env['WINEPREFIX']=str(alias);self.assertFalse(self.authorize())
        self.assertFalse((self.prefix/'.mnm-palette-cache').exists())

    def test_timing_versions_keep_persistence_statistics_separate_from_clocks(self):
        import struct
        events=b'MNMMENU1'+bytes(8)
        for version in (1,2):
            timing=b'MNMMLP01'+struct.pack('<2I4I',version,16,0,0,123,1)
            if version==2:timing+=struct.pack('<4I',0,0xfffffffc,62,0)
            report=profile.analyze(events,timing);self.assertTrue(report['cache_installed'])
            self.assertEqual(report.get('cache_disk_loaded'),62 if version==2 else None)
        with self.assertRaises(ValueError):profile.analyze(events,timing[:8]+struct.pack('<I',3)+timing[12:])


if __name__=='__main__':unittest.main()
