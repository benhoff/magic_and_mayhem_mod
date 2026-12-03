#!/usr/bin/env python3
"""Compare portable wizard planner controls with pinned No-CD code."""
import argparse
from hashlib import sha256
import json
from pathlib import Path
import platform
import re
import shlex
import subprocess

from coverage_evidence import write_report
from original_x86 import PE32

ROOT = Path(__file__).resolve().parents[1]
PIN = '40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168'
RANGES = {
    0x41bbf0: 0x41bd3c, 0x446150: 0x446206, 0x446210: 0x4465f0,
    0x4465f0: 0x4465fd, 0x446600: 0x4466e7,
    0x41c880: 0x41c974, 0x44a3e0: 0x44a4fd, 0x44a500: 0x44ac93,
    0x44aca0: 0x44acb8, 0x44acc0: 0x44ae67,
}
STATUS_RANGES = {
    0x41e530: 0x41e67c, 0x4501f0: 0x4502a6, 0x4502b0: 0x450720,
    0x450720: 0x45072d, 0x450730: 0x45077d,
    0x41e7a0: 0x41e8ec, 0x4508b0: 0x450966, 0x450970: 0x450e72,
    0x450e80: 0x450e8d, 0x450e90: 0x450edd,
}
EFFECT_RANGES = {
    0x41e050: 0x41e19c, 0x44f3a0: 0x44f456, 0x44f460: 0x44f8c5,
    0x44f8d0: 0x44f8dd, 0x44f8e0: 0x44f9c7,
    0x420ac0: 0x420c0c, 0x45b5d0: 0x45b686, 0x45b690: 0x45bb00,
    0x45bb00: 0x45bb0d, 0x45bb10: 0x45bb5d,
}
ENCHANT_RANGES = {
    0x41cc70: 0x41cdbc, 0x44bca0: 0x44bd3d, 0x44bd40: 0x44c456,
    0x44c460: 0x44c46d, 0x44c470: 0x44c557,
    0x421230: 0x42137c, 0x45ca80: 0x45cb36, 0x45cb40: 0x45d1a8,
    0x45d1b0: 0x45d1bd, 0x45d1c0: 0x45d2a7,
}
MOVEMENT_RANGES = {
    0x41e2c0: 0x41e40c, 0x44faf0: 0x44fba6, 0x44fbb0: 0x450032,
    0x450040: 0x45004d, 0x450050: 0x4500ba,
    0x421480: 0x4215a0, 0x45d3e0: 0x45d4c1, 0x45d4d0: 0x45d788,
    0x45d790: 0x45d877, 0x45d880: 0x45d97d,
}
MANA_RANGES = {
    0x41ee00: 0x41ef4c, 0x4524d0: 0x4526c9, 0x4526d0: 0x4529a2,
    0x4529b0: 0x4529bd, 0x4529c0: 0x452a0d, 0x452a10: 0x452a99,
    0x41c660: 0x41c7ac, 0x44a0a0: 0x44a158, 0x44a160: 0x44a3ab,
    0x44a3c0: 0x44a3c6,
}
AREA_RANGES = {
    0x454250: 0x454345, 0x454350: 0x45496a, 0x454970: 0x454988,
    0x454990: 0x454a75, 0x454a80: 0x454cbc,
    0x454cc0: 0x454e0a, 0x454e10: 0x45543c, 0x455440: 0x455458,
    0x455460: 0x455545, 0x455550: 0x45578c,
}
ELEVATION_RANGES = {
    0x44d000: 0x44d10f, 0x44d120: 0x44d58b, 0x44d590: 0x44d5a8,
    0x44d5b0: 0x44d75c, 0x44d760: 0x44d96e,
    0x44c6a0: 0x44c795, 0x44c7a0: 0x44cce3, 0x44cd10: 0x44cd28,
    0x44cd30: 0x44ce4d, 0x44ce50: 0x44cffd,
}
CONTROL_SPELL_RANGES = {
    0x4455f0: 0x4456ff, 0x445700: 0x445ca9, 0x445cb0: 0x445cc8,
    0x445cd0: 0x445f1d, 0x445f20: 0x446142,
    0x44b080: 0x44b254, 0x44b260: 0x44b8bc, 0x44b8c0: 0x44b8d8,
    0x44b8e0: 0x44ba8f, 0x44ba90: 0x44bc9e,
}
TERRAIN_SPELL_RANGES = {
    0x455790: 0x4558ad, 0x4558b0: 0x4563f8, 0x456400: 0x456418,
    0x456420: 0x456505, 0x456510: 0x45674c,
    0x4570a0: 0x4571bd, 0x4571c0: 0x458046, 0x458050: 0x458068,
    0x458070: 0x458155, 0x458160: 0x4583a6,
}
BOMBARDMENT_RANGES = {
    0x447350: 0x4474cb, 0x4474d0: 0x447f25, 0x447f30: 0x447f4d,
    0x447f50: 0x447f61, 0x447f70: 0x4480ac,
    0x4480b0: 0x44822b, 0x448230: 0x448cd2, 0x448ce0: 0x448cfd,
    0x448d00: 0x448d11, 0x448d20: 0x448e5c,
}
SUMMON_EFFECT_RANGES = {
    0x45e5e0: 0x45e700, 0x45e700: 0x45ee0d, 0x45ee10: 0x45ee28,
    0x45ee30: 0x45ef15, 0x45ef20: 0x45f15c,
    0x45f160: 0x45f22b, 0x45f230: 0x45fab7, 0x45fac0: 0x45fad8,
    0x45fae0: 0x45fbc5, 0x45fbd0: 0x45fe0c,
}
TOTEM_LORELEI_RANGES = {
    0x45fe10: 0x45ff4a, 0x45ff50: 0x4605d0, 0x4605d0: 0x4605e8,
    0x4605f0: 0x4606d5, 0x4606e0: 0x46091c,
    0x460920: 0x460a81, 0x460ad0: 0x461549, 0x4615a0: 0x4615b8,
    0x4615c0: 0x4616a5, 0x4616b0: 0x4618ec,
}
BOLT_RANGES = {
    0x442e90: 0x442fad, 0x442fb0: 0x443418, 0x443420: 0x443438,
    0x443440: 0x4435e7, 0x4435f0: 0x4437fe,
    0x4518f0: 0x451a0d, 0x451a10: 0x452182, 0x452190: 0x4521a8,
    0x4521b0: 0x4522a4, 0x4522b0: 0x4524c6,
}
ENTANGLING_RANGES = {
    0x443800: 0x4438f5, 0x443900: 0x444583, 0x4445a0: 0x4445b8,
    0x4445c0: 0x4446a5, 0x4446b0: 0x444986, 0x44e4d0: 0x44e5d1,
    0x44e5e0: 0x44f030, 0x44f030: 0x44f048, 0x44f050: 0x44f135,
    0x44f140: 0x44f393,
}

SCOUT_RAISE_RANGES = {
    0x4534a0: 0x453743, 0x453750: 0x453efe, 0x453f00: 0x453f18,
    0x453f20: 0x454005, 0x454010: 0x45424c,
    0x449020: 0x44930c, 0x449310: 0x449c03, 0x449c10: 0x449c28,
    0x449c30: 0x449d15, 0x449d20: 0x44a099,
}

SCOUT_RAISE_SUPPORT = {
    0x40e2c0: 0x40e2cd, 0x40e8d0: 0x40e8dd, 0x40eec0: 0x40eecd,
    0x40e650: 0x40e672, 0x412ab0: 0x412aba, 0x4132e0: 0x413302,
    0x414880: 0x414883, 0x419920: 0x419984, 0x40a6b0: 0x40a704,
    0x40e4e0: 0x40e50d, 0x40eb70: 0x40eb9d, 0x4623c0: 0x4623d3, 0x4623e0: 0x4623e3,
    0x5c5bfc: 0x5c5c10, 0x5c56cc: 0x5c56e8, 0x5c54f0: 0x5c550c,
}

ACTOR_UTILITY_RANGES = {
    0x452aa0: 0x452b95, 0x452ba0: 0x453134, 0x453140: 0x453158,
    0x453160: 0x453282, 0x453290: 0x45349e,
    0x4618f0: 0x461c08, 0x461c10: 0x462085, 0x462090: 0x4620a8,
    0x4620b0: 0x462195, 0x4621a0: 0x462358,
}

GROUND_EFFECT_RANGES = {
    0x45a9c0: 0x45ab24, 0x45ab30: 0x45b277, 0x45b280: 0x45b298,
    0x45b2a0: 0x45b385, 0x45b390: 0x45b5cc, 0x45bc90: 0x45bdf4,
    0x45be00: 0x45c722, 0x45c730: 0x45c748, 0x45c750: 0x45c835,
    0x45c840: 0x45ca7c,
}

FIRE_SPELL_RANGES = {
    0x4583b0: 0x4584cd, 0x458610: 0x45929b, 0x4592a0: 0x4592b8,
    0x4592c0: 0x4593a5, 0x4593b0: 0x4595ec, 0x4595f0: 0x4597d6,
    0x4597e0: 0x45a667, 0x45a670: 0x45a688, 0x45a690: 0x45a775,
    0x45a780: 0x45a9bc,
}

AREA_DAMAGE_RANGES = {
    0x44d9f0: 0x44db06, 0x44db10: 0x44e174, 0x44e180: 0x44e198,
    0x44e1a0: 0x44e285, 0x44e290: 0x44e4cc,
    0x456750: 0x45686d, 0x456870: 0x456de1, 0x456df0: 0x456e08,
    0x456e10: 0x456ef5, 0x456f00: 0x45709f,
}
FINAL_RANGES = {
    0x438b90: 0x438c63, 0x438c70: 0x439b34, 0x427650: 0x42780a,
    0x439b40: 0x439b63, 0x439b70: 0x439e6b,
    0x451010: 0x451192, 0x4511a0: 0x451722, 0x451730: 0x451741, 0x451750: 0x4518ec,
    0x444990: 0x444b66, 0x444b70: 0x44534d, 0x445350: 0x445369,
    0x445370: 0x44538e, 0x445390: 0x4455eb,
    0x45d980: 0x45db60, 0x45db60: 0x45df15, 0x45df20: 0x45e1d6,
    0x45e1e0: 0x45e2b5, 0x45e2c0: 0x45e5d3,
    0x446820: 0x446891, 0x4468a0: 0x446f55, 0x446f60: 0x446f78,
    0x446f80: 0x447068, 0x447070: 0x447350,
}
FINAL_SUPPORT = {
    0x40e2c0: 0x40e2cd, 0x40e8d0: 0x40e8dd, 0x40eec0: 0x40eecd,
    0x40e4e0: 0x40e50d, 0x40eb70: 0x40eb9d, 0x4eac10: 0x4eac9f,
    0x4eaca0: 0x4eacb1, 0x462390: 0x4623a3, 0x464c50: 0x464c78,
    0x412ab0: 0x412aba, 0x5c5388: 0x5c53a8, 0x5c5a88: 0x5c5a90,
    0x5c5b98: 0x5c5ba0, 0x5c5bc0: 0x5c5bc4,
    0x5c59f8: 0x5c5a10, 0x5c565c: 0x5c5674, 0x5c5448: 0x5c5460,
    0x5c5838: 0x5c5850, 0x5c549c: 0x5c54b4,
}

STATUS_SUPPORT = {0x40e290: 0x40e2b8, 0x40e8a0: 0x40e8c8, 0x40eeb0: 0x40eebb,
                  0x44d110: 0x44d117}
SUPPORT = {0x40e2c0: 0x40e2cd, 0x40e8d0: 0x40e8dd, 0x40eec0: 0x40eecd,
           0x44d110: 0x44d117, 0x44ccf0: 0x44ccfd, 0x44cd00: 0x44cd0d, 0x464c50: 0x464c78}
SOURCES = (
    *('reconstruction/creature-ai/' + name for name in (
        'CMakeLists.txt', 'owner_campaign_wizard.hpp', 'owner_campaign_wizard_detail.hpp',
        'owner_campaign_numeric.hpp', 'owner_campaign_tasks.hpp',
        'wizard_target_task.cpp', 'wizard_target_task.hpp')),
    *('reconstruction/combat/' + name for name in (
        'autonomy.hpp', 'ai.hpp', 'control.hpp', 'melee.hpp')),
    'tests/rts-controls-freestanding32.h',
    'tools/test-owner-campaign-wizard.py', 'tools/original_x86.py',
)


def fingerprints(paths):
    return {path: sha256((ROOT/path).read_bytes()).hexdigest() for path in paths}


def checks(output, label):
    result = re.search(rf'^{label} (\d+) checks$', output, re.M)
    if not result or not int(result[1]):
        raise ValueError(f'{label}: check count missing')
    return int(result[1])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    choices = parser.add_mutually_exclusive_group()
    choices.add_argument('--status', dest='family', action='store_const', const='status',
                         help='Compare spells 78 and 84')
    choices.add_argument('--effects', dest='family', action='store_const', const='effects',
                         help='Compare spells 74 and 85')
    choices.add_argument('--enchant', dest='family', action='store_const', const='enchant',
                         help='Compare spells 79 and 42')
    choices.add_argument('--movement', dest='family', action='store_const', const='movement',
                         help='Compare Excalibur and Haste')
    choices.add_argument('--mana', dest='family', action='store_const', const='mana',
                         help='Compare Unsummon and mana reserve planning')
    choices.add_argument('--area', dest='family', action='store_const', const='area',
                         help='Compare Magic Mist and Terror')
    choices.add_argument('--elevation', dest='family', action='store_const', const='elevation',
                         help='Compare Earthbind and Levitate')
    choices.add_argument('--control-spells', dest='family', action='store_const', const='control-spells',
                         help='Compare Gorgon Stare and Subversion')
    choices.add_argument('--terrain-spells', dest='family', action='store_const', const='terrain-spells',
                         help='Compare Bury and Disenchant')
    choices.add_argument('--bombardment', dest='family', action='store_const', const='bombardment',
                         help='Compare Storm Lightning and Meteor Shower')
    choices.add_argument('--summon-effects', dest='family', action='store_const', const='summon-effects',
                         help='Compare Guardian and Totem of Life')
    choices.add_argument('--totem-lorelei', dest='family', action='store_const', const='totem-lorelei',
                         help='Compare Totem of Fear and Lorelei')
    choices.add_argument('--bolts', dest='family', action='store_const', const='bolts',
                         help='Compare Fireball and Chain Lightning')
    choices.add_argument('--area-damage', dest='family', action='store_const', const='area-damage',
                         help='Compare Pestilence and Judgement')
    choices.add_argument('--fire-spells', dest='family', action='store_const', const='fire-spells',
                         help='Compare Fire and Super Fireball')
    choices.add_argument('--ground-effects', dest='family', action='store_const', const='ground-effects',
                         help='Compare Sloth and Tornado')
    choices.add_argument('--entangling', dest='family', action='store_const', const='entangling',
                         help='Compare Gooey Blob and Tangle Vine')
    choices.add_argument('--actor-utility', dest='family', action='store_const', const='actor-utility',
                         help='Compare Lure and Illusion')
    choices.add_argument('--scout-raise', dest='family', action='store_const', const='scout-raise',
                         help='Compare Spying Eye and Raise Dead')
    choices.add_argument('--final', dest='family', action='store_const', const='final',
                         help='Compare regional movement, Teleport, Lightning, group Haste and script casting')
    parser.set_defaults(family='wizard')
    parser.add_argument('--original-root', type=Path, default=ROOT)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--report', type=Path, required=True)
    args = parser.parse_args()
    out = args.output.resolve()
    if out.exists() or not out.is_relative_to(ROOT/'working') or args.report.exists():
        parser.error('Require fresh output under working/ and a new report')
    out.mkdir(parents=True)
    family = args.family
    ranges, support, extra = {
        'enchant': (ENCHANT_RANGES, SUPPORT | STATUS_SUPPORT | {
            0x411e50: 0x411e6e, 0x40e650: 0x40e672, 0x4132e0: 0x413302,
            0x40e4e0: 0x40e50d, 0x40eb70: 0x40eb9d, 0x4eac10: 0x4eac9f,
            0x4eaca0: 0x4eacb1, 0x4114c0: 0x4114e8, 0x411500: 0x411526,
            0x411530: 0x41153c, 0x5c5a88: 0x5c5a90, 0x5c5b98: 0x5c5ba0,
        }, ('owner_campaign_enchant.cpp', 'owner_campaign_enchant.hpp', 'owner_campaign_status.hpp',
            '../pathfinding/route_search.cpp', '../pathfinding/route_search.hpp')),
        'movement': (MOVEMENT_RANGES, SUPPORT | STATUS_SUPPORT | {
            0x40e4e0: 0x40e50d, 0x40eb70: 0x40eb9d, 0x4eac10: 0x4eac9f,
            0x4eaca0: 0x4eacb1, 0x5c5388: 0x5c538c, 0x5c5b98: 0x5c5ba0,
        }, ('owner_campaign_movement_spells.cpp', 'owner_campaign_movement_spells.hpp',
            'owner_campaign_status.hpp', '../pathfinding/route_search.cpp', '../pathfinding/route_search.hpp')),
        'mana': (MANA_RANGES, STATUS_SUPPORT | {
            0x40e2c0: 0x40e2cd, 0x40e8d0: 0x40e8dd,
            0x40e4e0: 0x40e50d, 0x40eb70: 0x40eb9d, 0x412aa0: 0x412aae,
            0x4eac10: 0x4eac9f, 0x4eaca0: 0x4eacb1, 0x5c5388: 0x5c53a8,
            0x5c5a88: 0x5c5a90, 0x5c5b90: 0x5c5bec,
        }, ('owner_campaign_mana.cpp', 'owner_campaign_mana.hpp', 'owner_campaign_status.hpp',
            'wizard_spell_control.hpp', '../pathfinding/route_search.cpp', '../pathfinding/route_search.hpp')),
        'area': (AREA_RANGES, SUPPORT | STATUS_SUPPORT | {
            0x40e650: 0x40e672, 0x4132e0: 0x413302, 0x40e4e0: 0x40e50d,
            0x40eb70: 0x40eb9d, 0x419920: 0x419984, 0x40a6b0: 0x40a704,
            0x4eac10: 0x4eac9f, 0x4eaca0: 0x4eacb1, 0x5c5be0: 0x5c5be8,
        }, ('owner_campaign_area.cpp', 'owner_campaign_area.hpp', 'owner_campaign_area_detail.hpp',
            'owner_campaign_status.hpp',
            '../pathfinding/route_search.cpp', '../pathfinding/route_search.hpp')),
        'elevation': (ELEVATION_RANGES, SUPPORT | STATUS_SUPPORT | {
            0x40e650: 0x40e672, 0x4132e0: 0x413302, 0x513c20: 0x513cbf,
            0x40a710: 0x40a758, 0x40f7a0: 0x40f7cb, 0x40fb00: 0x40fb2b,
            0x4114c0: 0x4114e8, 0x411500: 0x411528, 0x411530: 0x41153b,
            0x414860: 0x414863, 0x414870: 0x414873, 0x414880: 0x414883,
            0x5c5be0: 0x5c5be8,
        }, ('owner_campaign_elevation.cpp', 'owner_campaign_elevation.hpp', 'owner_campaign_status.hpp')),
        'control-spells': (CONTROL_SPELL_RANGES, SUPPORT | STATUS_SUPPORT | {
            0x40e650: 0x40e672, 0x4132e0: 0x413302, 0x40e4e0: 0x40e50d, 0x40eb70: 0x40eb9d,
            0x4eac10: 0x4eac9f, 0x4eaca0: 0x4eacb1,
            0x40a710: 0x40a758, 0x40f7a0: 0x40f7cb, 0x40fb00: 0x40fb2b,
            0x4114c0: 0x4114e8, 0x411500: 0x411528, 0x411530: 0x41153b,
            0x414860: 0x414863, 0x414870: 0x414873, 0x414880: 0x414883,
            0x5c5bf8: 0x5c5bfc,
        }, ('owner_campaign_control_spells.cpp', 'owner_campaign_control_spells.hpp',
            'owner_campaign_elevation.hpp', 'owner_campaign_status.hpp',
            '../pathfinding/route_search.cpp', '../pathfinding/route_search.hpp')),
        'terrain-spells': (TERRAIN_SPELL_RANGES, SUPPORT | STATUS_SUPPORT | {
            0x40e650: 0x40e672, 0x4132e0: 0x413302, 0x419920: 0x419984,
            0x40a6b0: 0x40a704, 0x40e7d0: 0x40e7d9, 0x40eda0: 0x40eda9,
            0x40e4e0: 0x40e50d, 0x40eb70: 0x40eb9d, 0x466870: 0x4668b0,
        }, ('owner_campaign_terrain_spells.cpp', 'owner_campaign_terrain_spells.hpp', 'owner_campaign_effect_ray.hpp',
            'owner_campaign_area_detail.hpp', 'owner_campaign_area.hpp', 'owner_campaign_status.hpp',
            '../pathfinding/route_search.cpp', '../pathfinding/route_search.hpp')),
        'bombardment': (BOMBARDMENT_RANGES, STATUS_SUPPORT | {
            0x40e2c0: 0x40e2cd, 0x40e8d0: 0x40e8dd, 0x40eec0: 0x40eecd,
            0x40e650: 0x40e672, 0x4132e0: 0x413302, 0x40e4e0: 0x40e50d,
            0x40eb70: 0x40eb9d, 0x429b50: 0x429b56, 0x462390: 0x4623a3,
            0x462a90: 0x462ab2, 0x4623b0: 0x4623b3,
            0x5c5388: 0x5c538c, 0x5c5bb8: 0x5c5bc4,
        }, ('owner_campaign_bombardment.cpp', 'owner_campaign_bombardment.hpp',
            'owner_campaign_area.hpp', 'owner_campaign_area_detail.hpp',
            'owner_campaign_status.hpp', '../pathfinding/route_search.cpp', '../pathfinding/route_search.hpp')),
        'summon-effects': (SUMMON_EFFECT_RANGES, STATUS_SUPPORT | {
            0x40e2c0: 0x40e2cd, 0x40e8d0: 0x40e8dd, 0x40eec0: 0x40eecd,
            0x4132e0: 0x413302, 0x419920: 0x419984, 0x40a6b0: 0x40a704,
            0x40e4e0: 0x40e50d, 0x40eb70: 0x40eb9d, 0x466870: 0x4668b0,
            0x5c53b0: 0x5c53b4, 0x5c5b90: 0x5c5b98, 0x5c5be0: 0x5c5be8,
            0x5c5854: 0x5c5870, 0x5c5870: 0x5c588c,
        }, ('owner_campaign_summon_effects.cpp', 'owner_campaign_summon_effects.hpp',
            'owner_campaign_area.hpp', 'owner_campaign_area_detail.hpp',
            'owner_campaign_status.hpp', '../pathfinding/route_search.cpp', '../pathfinding/route_search.hpp')),
        'totem-lorelei': (TOTEM_LORELEI_RANGES, STATUS_SUPPORT | {
            0x40e2c0: 0x40e2cd, 0x40e8d0: 0x40e8dd, 0x40eec0: 0x40eecd,
            0x40e650: 0x40e672, 0x4132e0: 0x413302, 0x419920: 0x419984,
            0x40a6b0: 0x40a704, 0x40e4e0: 0x40e50d, 0x40eb70: 0x40eb9d,
            0x442090: 0x442099, 0x4420a0: 0x4420a9, 0x466870: 0x4668b0,
            0x460a84: 0x460ac3, 0x5c53b0: 0x5c53b4, 0x5c5bb8: 0x5c5bc0,
            0x5c5be0: 0x5c5be8, 0x5c588c: 0x5c58a8, 0x5c58a8: 0x5c58c4,
        }, ('owner_campaign_summon_effects.cpp', 'owner_campaign_summon_effects.hpp',
            'owner_campaign_area.hpp', 'owner_campaign_area_detail.hpp',
            'owner_campaign_status.hpp', '../pathfinding/route_search.cpp', '../pathfinding/route_search.hpp')),
        'bolts': (BOLT_RANGES, STATUS_SUPPORT | {
            0x40e2c0: 0x40e2cd, 0x40e8d0: 0x40e8dd, 0x40eec0: 0x40eecd,
            0x44ccf0: 0x44ccfd, 0x44cd00: 0x44cd0d,
            0x40e650: 0x40e672, 0x4132e0: 0x413302, 0x4114c0: 0x4114e8,
            0x411500: 0x411528, 0x411530: 0x41153b, 0x414860: 0x414863,
            0x414870: 0x414873, 0x414880: 0x414883, 0x4f4b30: 0x4f4b9c,
            0x4eac10: 0x4eac9f, 0x5c5388: 0x5c538c, 0x5c5b90: 0x5c5ba0,
            0x5c5410: 0x5c542c, 0x5c5678: 0x5c5694,
        }, ('owner_campaign_bolts.cpp', 'owner_campaign_bolts.hpp',
            'owner_campaign_elevation.hpp', 'owner_campaign_area.hpp', 'owner_campaign_area_detail.hpp',
            'owner_campaign_status.hpp', '../pathfinding/route_search.cpp', '../pathfinding/route_search.hpp')),
        'area-damage': (AREA_DAMAGE_RANGES, STATUS_SUPPORT | {
            0x40e2c0: 0x40e2cd, 0x40e8d0: 0x40e8dd, 0x40eec0: 0x40eecd,
            0x40e650: 0x40e672, 0x4132e0: 0x413302, 0x419920: 0x419984,
            0x40a6b0: 0x40a704, 0x40e4e0: 0x40e50d, 0x40eb70: 0x40eb9d,
            0x461550: 0x461593, 0x4df200: 0x4df22e, 0x466870: 0x4668b0,
            0x5c5bf8: 0x5c5bfc, 0x5c5be0: 0x5c5be8, 0x5c5598: 0x5c55b4,
            0x5c573c: 0x5c5758,
        }, ('owner_campaign_area_damage.cpp', 'owner_campaign_area_damage.hpp',
            'owner_campaign_area.hpp', 'owner_campaign_area_detail.hpp',
            'owner_campaign_status.hpp', '../pathfinding/route_search.cpp', '../pathfinding/route_search.hpp')),
        'fire-spells': (FIRE_SPELL_RANGES, STATUS_SUPPORT | {
            0x40e250: 0x40e285, 0x40e2c0: 0x40e2cd, 0x40e8d0: 0x40e8dd, 0x40eec0: 0x40eecd,
            0x40e650: 0x40e672, 0x4132e0: 0x413302, 0x419920: 0x419984,
            0x40a6b0: 0x40a704, 0x40e7d0: 0x40e7d9, 0x40eda0: 0x40eda9,
            0x40e4e0: 0x40e50d, 0x40eb70: 0x40eb9d,
            0x414bc0: 0x414cbe, 0x417350: 0x417491, 0x4584d0: 0x45860a,
            0x462390: 0x4623a3, 0x4623b0: 0x4623b3,
            0x5c5b90: 0x5c5b98, 0x5c5774: 0x5c5790, 0x5c5790: 0x5c57ac,
        }, ('owner_campaign_fire_spells.cpp', 'owner_campaign_fire_spells.hpp',
            'owner_campaign_effect_ray.hpp', 'owner_campaign_bombardment.hpp',
            'owner_campaign_area.hpp', 'owner_campaign_area_detail.hpp', 'owner_campaign_status.hpp',
            '../pathfinding/route_search.cpp', '../pathfinding/route_search.hpp')),
        'ground-effects': (GROUND_EFFECT_RANGES, STATUS_SUPPORT | {
            0x40e250: 0x40e285, 0x40e2c0: 0x40e2cd, 0x40e8d0: 0x40e8dd, 0x40eec0: 0x40eecd,
            0x40e650: 0x40e672, 0x4132e0: 0x413302, 0x419920: 0x419984,
            0x40a6b0: 0x40a704, 0x40e4e0: 0x40e50d, 0x40eb70: 0x40eb9d,
            0x4eac10: 0x4eac9f, 0x4eaca0: 0x4eacb1, 0x51e470: 0x51e497,
            0x5c5be0: 0x5c5be8, 0x5c57ac: 0x5c57c8, 0x5c57e4: 0x5c5800,
        }, ('owner_campaign_ground_effects.cpp', 'owner_campaign_ground_effects.hpp',
            'owner_campaign_area.hpp', 'owner_campaign_area_detail.hpp', 'owner_campaign_status.hpp',
            '../pathfinding/route_search.cpp', '../pathfinding/route_search.hpp')),
        'entangling': (ENTANGLING_RANGES, STATUS_SUPPORT | {
            0x40e250: 0x40e285, 0x40e2c0: 0x40e2cd, 0x40e8d0: 0x40e8dd, 0x40eec0: 0x40eecd,
            0x40e650: 0x40e672, 0x4132e0: 0x413302, 0x40ac20: 0x40ac6c, 0x40a6b0: 0x40a704,
            0x40e4e0: 0x40e50d, 0x40eb70: 0x40eb9d, 0x440180: 0x4401e6, 0x440470: 0x440483,
            0x441560: 0x4415d4, 0x444584: 0x4445a0, 0x51e470: 0x51e497,
            0x5c542c: 0x5c5448, 0x5c55d0: 0x5c55ec,
        }, ('owner_campaign_entangling.cpp', 'owner_campaign_entangling.hpp',
            'owner_campaign_area.hpp', 'owner_campaign_area_detail.hpp', 'owner_campaign_status.hpp',
            '../pathfinding/route_search.cpp', '../pathfinding/route_search.hpp',
            '../pathfinding/route_request.hpp')),
        'actor-utility': (ACTOR_UTILITY_RANGES, STATUS_SUPPORT | {
            0x40e2c0: 0x40e2cd, 0x40e8d0: 0x40e8dd, 0x40eec0: 0x40eecd,
            0x40e650: 0x40e672, 0x412ab0: 0x412aba, 0x4132e0: 0x413302,
            0x419920: 0x419984, 0x40a6b0: 0x40a704, 0x40e4e0: 0x40e50d, 0x40eb70: 0x40eb9d,
            0x5c5bc0: 0x5c5bc4, 0x5c5be0: 0x5c5be8, 0x5c5c10: 0x5c5c18,
            0x5c56b0: 0x5c56cc, 0x5c58c4: 0x5c58e0,
        }, ('owner_campaign_actor_utility.cpp', 'owner_campaign_actor_utility.hpp',
            'owner_campaign_elevation.hpp', 'owner_campaign_status.hpp', 'owner_campaign_area.hpp',
            'owner_campaign_area_detail.hpp', '../pathfinding/route_search.cpp',
            '../pathfinding/route_search.hpp', '../pathfinding/route_request.hpp', 'wizard_projectile_task.hpp')),
        'scout-raise': (SCOUT_RAISE_RANGES, STATUS_SUPPORT | SCOUT_RAISE_SUPPORT,
                        ('owner_campaign_scout_raise.cpp', 'owner_campaign_scout_raise.hpp',
                         'owner_campaign_area.hpp', 'owner_campaign_area_detail.hpp',
                         'owner_campaign_status.hpp', 'wizard_projectile_task.hpp',
                         '../pathfinding/route_search.cpp', '../pathfinding/route_search.hpp',
                         '../pathfinding/route_request.hpp')),
        'final': (FINAL_RANGES, STATUS_SUPPORT | FINAL_SUPPORT,
                  (*('owner_campaign_' + name + ext
                     for name in ('kind11', 'teleport', 'lightning', 'group_haste', 'script_cast')
                     for ext in ('.cpp', '.hpp')),
                   'owner_campaign_status.hpp', 'owner_campaign_area.hpp',
                   'owner_campaign_area_detail.hpp', 'owner_task_lifecycle.hpp',
                   'owner_kind6_planning.hpp', 'regional_navigation.cpp', 'regional_navigation.hpp',
                   'owner_campaign_candidates.hpp', '../pathfinding/route_neighbors.hpp',
                   '../combat/melee.cpp', '../pathfinding/route_search.cpp',
                   '../pathfinding/route_search.hpp', '../pathfinding/route_request.hpp')),
        'wizard': (RANGES, SUPPORT,
                   ('owner_campaign_wizard.cpp', 'wizard_projectile_task.cpp', 'wizard_projectile_task.hpp')),
        'status': (STATUS_RANGES, STATUS_SUPPORT,
                   ('owner_campaign_status.cpp', 'owner_campaign_status.hpp')),
        'effects': (EFFECT_RANGES, STATUS_SUPPORT | {0x464c50: 0x464c78},
                    ('owner_campaign_ally_effect.cpp', 'owner_campaign_ally_effect.hpp', 'owner_campaign_status.hpp')),
    }[family]
    target = f'owner-campaign-{family}-test'
    reference_path = f'tests/owner-campaign-{family}-original-test.c'
    paths = (*SOURCES, *((ROOT/'reconstruction/creature-ai'/name).resolve().relative_to(ROOT).as_posix()
                         for name in extra),
             f'tests/{target}.cpp', reference_path)
    source_hashes = fingerprints(paths)
    original_root = args.original_root.resolve()
    original = original_root/'original/Arcane_Nocd/Chaos.exe'
    manifest = original_root/'tools/original-manifest.sh'
    report = dict(schema=1, success=False, original_sha256=PIN,
                  sources=source_hashes, commands=[], logs={})

    def run(label, args):
        command = list(map(str, args))
        report['commands'].append(command)
        result = subprocess.run(command, capture_output=True, text=True, cwd=ROOT, timeout=120)
        report['logs'][label] = result.stdout + result.stderr
        result.check_returncode()
        return result.stdout

    try:
        run('original-before', [manifest, 'verify'])
        image = PE32(original.read_bytes())
        if image.sha256 != PIN:
            raise ValueError('Unsupported original build')
        regions = {start: image.read(start, end-start) for start, end in (ranges | support).items()}
        report['original_methods'] = {
            hex(start): dict(end=end, sha256=sha256(regions[start]).hexdigest(),
                             anchor=regions[start][:16].hex()) for start, end in ranges.items()
        }
        report['support_bodies'] = {
            hex(start): dict(end=end, sha256=sha256(regions[start]).hexdigest())
            for start, end in support.items()
        }
        build = out/'native'
        run('configure', ['cmake', '-S', ROOT/'reconstruction/creature-ai', '-B', build,
                          '-G', 'Ninja', '-DCMAKE_CXX_COMPILER=clang++', '-DCMAKE_BUILD_TYPE=Release'])
        run('build', ['cmake', '--build', build, '-j', '2', '--target', target])
        native = build/target
        native_output = run('native', [native])
        rows = ''.join(f'{{{start:#x}, {len(data)}, (const unsigned char[]){{'
                       + ','.join(map(str, data)) + '}},\n' for start, data in regions.items())
        (out/'campaign-wizard-original.inc').write_text(
            'static const struct { uintptr_t address; unsigned size; const unsigned char *bytes; } bodies[] = {\n'
            + rows + '};\n')
        reference = out/'original'
        run('build-reference', ['clang', '--target=i386-linux-gnu', '-std=c17', '-O2',
            '-Wall', '-Wextra', '-Werror', '-Wno-unused-function', '-ffreestanding',
            '-mstackrealign', '-fno-builtin', '-fno-stack-protector', '-fno-pie', '-nostdlib', '-static',
            '-fuse-ld=lld', '-Wl,-e,_start,--image-base=0x10000000',
            '-I', out, ROOT/reference_path, '-o', reference])
        if platform.machine() in ('arm64', 'aarch64'):
            guest, stdout = out/'guest.sh', out/'guest.stdout'
            guest.write_text(shlex.join(['FEXInterpreter', str(reference)])
                             + ' > ' + shlex.quote(str(stdout)) + ' 2>&1\n')
            try:
                run('muvm', ['muvm', '--', '/bin/sh', guest])
            finally:
                if stdout.is_file():
                    report['logs']['original'] = stdout.read_text()
            original_output = stdout.read_text()
        else:
            original_output = run('original', [reference])
        report.update(native_checks=checks(native_output, f'portable campaign {family}:'),
                      original_checks=checks(original_output, f'original campaign {family}:'),
                      original_executed=[hex(start) for start in ranges],
                      binaries={path.name: sha256(path.read_bytes()).hexdigest()
                                for path in (native, reference)})
        report['success'] = True
    except (ValueError, OSError, subprocess.SubprocessError) as error:
        report['error'] = str(error)
        raise
    finally:
        try:
            after = run('original-after', [manifest, 'verify'])
            report['original_unchanged'] = (sha256(original.read_bytes()).hexdigest() == PIN
                                            and after == report['logs'].get('original-before'))
            report['sources_stable'] = fingerprints(paths) == source_hashes
            report['success'] &= report['original_unchanged'] and report['sources_stable']
        finally:
            digest = write_report(ROOT, args.report, (json.dumps(report, indent=2) + '\n').encode())
            print(digest)
    return 0 if report['success'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
