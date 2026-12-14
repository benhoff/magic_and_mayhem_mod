"""Strict reader and descriptive analysis of bounded MNMCBT01 observations.

There is no route search, command generation or shadow geometry in this module.
Cross-frame identity is observational, never a creature generation/order serial.
"""
import hashlib
from pathlib import Path
import struct

HEADER = struct.pack('<16I', 0x434d4e4d, 0x31305442, 1, 16, 64, 512,
                     0x40209ca7, 0xe4b, 256, *([0] * 7))
MAX_BYTES = 64 + 512 * (128 + 256 * 256) + 64
FIELDS = ('slot type owner active health profile width height x y z fine_x fine_y fine_z '
          'behavior pending action target chosen_x chosen_y chosen_z destination_x destination_y destination_z '
          'route_cursor route_count next_x next_y next_z next_valid progress step duration accumulator '
          'motion command_mode engaged incoming cooldown route_phase route_mode renewal route_changed '
          'displacement_owner displacement_pause displacement_active displacement_x displacement_y displacement_z '
          'direction type_3c target_relation type_44 object_104 object_723 form counter_0 counter_1 counter_2 '
          'block_71c block_71d queued_flag follow mana').split()
SIGNED = {'health', 'mana', 'x', 'y', 'z', 'fine_x', 'fine_y', 'fine_z',
          'chosen_x', 'chosen_y', 'chosen_z', 'destination_x', 'destination_y', 'destination_z',
          'next_x', 'next_y', 'next_z', 'displacement_x', 'displacement_y', 'displacement_z'}


def signed(value):
    return value if value < 0x80000000 else value - 0x100000000


def read_trace(path):
    path = Path(path)
    if not path.is_file() or path.stat().st_size > MAX_BYTES:
        raise ValueError('Combat trace is absent or exceeds its bound')
    return decode(path.read_bytes())


def decode(data, *, complete=True):
    if len(data) > MAX_BYTES or data[:64] != HEADER:
        raise ValueError('Invalid combat trace header/bound')
    offset = 64
    frames = []
    previous = None
    while offset + 64 <= len(data):
        h = struct.unpack_from('<16I', data, offset)
        if h[0] == 3:
            if offset + 64 != len(data) or h[1] != len(frames) or h[7] or any(h[8:]):
                raise ValueError('Invalid combat trace footer')
            if h[3] not in (1, 2) or (h[3] == 1) != (len(frames) == 512):
                raise ValueError('Failed/exhaustion footer mismatch')
            if previous and h[2] != previous[2]:
                raise ValueError('Footer epoch mismatch')
            return dict(complete=True, frames=frames, footer=dict(reason=h[3], rejected=h[4], duplicates=h[5],
                        untriggered=h[6]), sha256=hashlib.sha256(data).hexdigest())
        if (h[0] != 1 or h[1] != len(frames) + 1 or h[1] > 512 or not h[2]
                or not h[5] or not h[6] or not h[7] or not 1 <= h[8] <= 256 or h[9] > h[8]
                or not 4 <= h[10] <= 256 or not 4 <= h[11] <= 256 or not 1 <= h[12] <= 32
                or h[14] != 1 or h[15] != 32 + h[9] * 64):
            raise ValueError('Invalid combat frame header')
        if previous:
            if h[2] < previous[2] or h[5] != previous[5]:
                raise ValueError('Epoch/thread mismatch')
            if h[2] == previous[2] and (h[3] <= previous[3]
                    or h[6:9] != previous[6:9] or h[10:13] != previous[10:13]):
                raise ValueError('Unannounced map/pool/tick discontinuity')
        end = offset + 4 * h[15]
        if end > len(data):
            if not complete:break
            raise ValueError('Truncated combat frame')
        body = data[offset:end - 64]
        digest = 2166136261
        for byte in body:
            digest = ((digest ^ byte) * 16777619) & 0xffffffff
        tail = struct.unpack_from('<16I', data, end - 64)
        expected = [2, h[1], h[2], h[3], 0, 0, 0, 0, 0, h[9], 0, 0, 0, 0, 0, digest]
        if tuple(expected) != tail:
            raise ValueError('Combat frame checksum/trailer mismatch')
        actors = {}
        for i in range(h[9]):
            words = struct.unpack_from('<64I', data, offset + 64 + i * 256)
            a = {key: signed(value) if key in SIGNED else value for key, value in zip(FIELDS, words)}
            if (a['slot'] in actors or a['slot'] >= h[8] or not a['active'] or not a['profile']
                    or a['target_relation'] not in (*range(256), 0xffffffff)
                    or a['next_valid'] != int(0 < a['route_count'] <= 16 and a['route_cursor'] < a['route_count'])):
                raise ValueError('Invalid combat actor record')
            actors[a['slot']] = a
        frames.append(dict(sequence=h[1], epoch=h[2], tick=h[3], milliseconds=h[4], thread=h[5],
                           dimensions=h[10:13], trigger=h[13], actors=actors))
        previous = h
        offset = end
    if not complete:
        return dict(complete=False,frames=frames,footer=None,sha256=hashlib.sha256(data).hexdigest())
    raise ValueError('Combat trace has no complete footer')


def point(a, prefix=''):
    return tuple(a[prefix + axis] for axis in ('x', 'y', 'z'))


def observed_identity(a):
    return tuple(a[k] for k in ('slot', 'type', 'owner', 'profile', 'width', 'height', 'form'))


def cohorts(frame):
    groups = {}
    actors = frame['actors']
    for a in actors.values():
        t = actors.get(a['target'])
        if (a['health'] > 0 and a['behavior'] == 3 and a['target_relation'] == 0 and t
                and t['slot'] != a['slot'] and t['health'] > 0):
            groups.setdefault((a['owner'], t['slot']), []).append(a)
    return {key: values for key, values in groups.items() if len(values) >= 2}


def overlap(a, position, b, dimensions):
    # Contact with an occupied next route footprint is descriptive only: the
    # original movement helper also checks terrain/diagonal/state exceptions.
    if not (1 <= a['width'] <= 2 and 1 <= b['width'] <= 2
            and 1 <= a['height'] <= 5 and 1 <= b['height'] <= 5):
        return False
    x, y, z = position
    if z >= b['z'] + b['height'] or b['z'] >= z + a['height']:
        return False
    return all({(position[k] + i) % dimensions[k] for i in range(a['width'])}
               & {(b[axis] + i) % dimensions[k] for i in range(b['width'])}
               for k, axis in enumerate(('x', 'y')))


def analyze(trace):
    if trace.get('complete') is False or trace.get('footer') is None:
        raise ValueError('A completed combat trace is required for analysis')
    counts = dict(cohort_frames=0, large_attacker_frames=0, maximum_attackers=0,
                  observed_target_changes=0, chosen_destination_changes=0, movement_destination_changes=0,
                  stationary_target_destination_changes=0, route_cursor_resets=0, action_changes=0,
                  fine_position_changes=0, unchanged_motion_frames=0, next_footprint_contact_frames=0,
                  target_health_decrease_frames=0)
    previous = None
    for frame in trace['frames']:
        groups = cohorts(frame)
        relevant = {a['slot'] for group in groups.values() for a in group}
        if groups:
            counts['cohort_frames'] += 1
            counts['maximum_attackers'] = max(counts['maximum_attackers'], *(len(g) for g in groups.values()))
            counts['large_attacker_frames'] += sum(frame['actors'][s]['width'] == 2 for s in relevant)
        for slot in relevant:
            a = frame['actors'][slot]
            if a['next_valid'] and any(b['slot'] != slot and b['health'] > 0
                    and overlap(a, point(a, 'next_'), b, frame['dimensions']) for b in frame['actors'].values()):
                counts['next_footprint_contact_frames'] += 1
        if previous and frame['epoch'] == previous['epoch']:
            old_actors = previous['actors']
            for a in frame['actors'].values():
                old = old_actors.get(a['slot'])
                if not old or observed_identity(a) != observed_identity(old) or min(a['health'], old['health']) <= 0:
                    continue
                if a['behavior'] != 3 or old['behavior'] != 3:
                    continue
                if a['target'] != old['target']:
                    counts['observed_target_changes'] += 1
                    continue
                if a['slot'] not in relevant:
                    continue
                changed = point(a, 'chosen_') != point(old, 'chosen_')
                counts['chosen_destination_changes'] += changed
                counts['movement_destination_changes'] += point(a, 'destination_') != point(old, 'destination_')
                counts['action_changes'] += a['action'] != old['action']
                counts['fine_position_changes'] += point(a, 'fine_') != point(old, 'fine_')
                counts['route_cursor_resets'] += bool(a['route_count'] and old['route_count'] and a['route_cursor'] < old['route_cursor'])
                counts['unchanged_motion_frames'] += bool(a['next_valid'] and (a['motion'] or a['command_mode'])
                    and point(a, 'fine_') == point(old, 'fine_') and a['progress'] == old['progress'])
                t, old_t = frame['actors'].get(a['target']), old_actors.get(a['target'])
                if (t and old_t and observed_identity(t) == observed_identity(old_t)
                        and point(t) == point(old_t) and point(t, 'fine_') == point(old_t, 'fine_')
                        and not t['motion'] and not old_t['motion']):
                    counts['stationary_target_destination_changes'] += changed
            targets = {target for _, target in groups}
            for slot in targets:
                a, b = frame['actors'][slot], old_actors.get(slot)
                if b and observed_identity(a) == observed_identity(b) and a['health'] < b['health']:
                    counts['target_health_decrease_frames'] += 1
        previous = frame
    return dict(schema=1, frames=len(trace['frames']), trace_sha256=trace['sha256'], footer=trace['footer'],
                observations=counts, live_provenance='Must be established by the acquisition report; bytes alone do not prove live execution',
                shadow=dict(eligible=False, reason='Missing snapshot-bound terrain, melee reach and viable approach providers; no allocation executed'),
                limitations=['Observed slot/profile continuity is not a lifetime generation or order serial',
                             'Post-update samples can miss changes within one update; counters do not prove a cause',
                             'Footprint contact is not an original legality verdict or deadlock proof',
                             'Health decreases are unattributed; actions are raw state values',
                             'Diagnostic overhead prevents timing/performance conclusions'])
