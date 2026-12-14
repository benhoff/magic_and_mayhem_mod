#!/usr/bin/env python3
"""Checklist source bounds, inventory semantics, unavailable data and literal HTML."""
import importlib.util
from pathlib import Path
import struct
import sys
import tempfile
import unittest
ROOT=Path(__file__).resolve().parents[1];sys.path.insert(0,str(ROOT/'tools'))
from campaign_ingredients import catalog,config,safe_asset,script_mask
spec=importlib.util.spec_from_file_location('checklist_page',ROOT/'tools/inspect-campaign-ingredients.py');page_module=importlib.util.module_from_spec(spec);spec.loader.exec_module(page_module)

class ChecklistTests(unittest.TestCase):
    def setUp(self):
        self.tmp=tempfile.TemporaryDirectory();self.root=Path(self.tmp.name);(self.root/'CFG').mkdir()
        (self.root/'CFG/mitt.cfg').write_text('[STRINGS]\n'+''.join(f'STR_{n:02}=Item {n}\n' for n in range(21)))
        for realm in ('Celtic','Greek','Medieval'):
            folder=self.root/'Realms'/realm;folder.mkdir(parents=True)
            (folder/f'{realm}.cfg').write_text('[REGION1]\nName=Test\nPath=Realms/'+realm+'\nSectionPreFix=Xsec\n')
            (folder/f'{realm}Script1.CFG').write_text('[EVENT_1]\nValid=True\nItemGained=2\n')
    def tearDown(self):self.tmp.cleanup()
    def test_supported_script_fields_and_bounds(self):
        path=self.root/'script.cfg';path.write_text('[HEADER]\nItemGained=9\n[EVENT_1]\nValid=TRUE\nItemGained=2\nArtefact1=105\nDependentArtefact=103\nSpeech=100% literal\n[EVENT_2]\nValid=False\nDeployedArtefact=117\n[EVENT_3]\nValid=True\nSpeechArtefact=121\nCharactersArtefact=19\n[EVENT_513]\nValid=True\nItemGained=20\n')
        self.assertEqual(script_mask(config(path)),(1<<2)|(1<<8)|(1<<6))
    def test_selected_placements_must_be_covered_by_script(self):
        folder=self.root/'Realms/Celtic';path=folder/'Celtic.cfg'
        path.write_text(path.read_text()+'Specific=(03,0,0,0)\n')
        mps=folder/'Xsec03.mps';mps.write_bytes(struct.pack('<4sIII10i',b'MPS\0',32,1,1,0,0,0,5,99,100,0,0,0,0))
        result=catalog(self.root);self.assertEqual(result['maps'][0]['placement_mask'],1<<2)
        data=bytearray(mps.read_bytes());struct.pack_into('<i',data,32,100);mps.write_bytes(data)
        with self.assertRaisesRegex(ValueError,'misses placed'):catalog(self.root)
    def test_missing_script_stays_unavailable(self):
        (self.root/'Realms/Celtic/CelticScript1.CFG').unlink()
        row=catalog(self.root)['maps'][0];self.assertFalse(row['known']);self.assertEqual(row['mask'],0)
    def test_unsafe_asset_paths_refuse(self):
        for name in ['../outside','/outside','Z:/outside']:
            with self.subTest(name=name),self.assertRaises(ValueError):safe_asset(self.root,name)
        (self.root/'redirect').symlink_to(self.root.parent,target_is_directory=True)
        with self.assertRaises(ValueError):safe_asset(self.root,'redirect/outside')
    def test_inventory_checklist_does_not_claim_past_pickups_or_xp(self):
        result=dict(save_input=dict(path='Ben.sav',sha256='a'*64),save=dict(realm='Greek',ingredient_ids=[2]),catalog=catalog(self.root))
        result['catalog']['maps'][0]['name']='<script>literal</script>'
        text=page_module.page(result)
        self.assertIn('1 of 21 spell ingredients owned',text);self.assertIn('Historical map XP remains unknown',text)
        self.assertIn('&lt;script&gt;literal&lt;/script&gt;',text);self.assertNotIn('<script>literal</script>',text)
        self.assertNotIn('completed successfully',text)
if __name__=='__main__':unittest.main()
