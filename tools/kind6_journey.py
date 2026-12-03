"""Join the guarded kind 6 offer, installed task and observed execution."""
import struct

from campaign_gameplay import signed
from summon_lineage import elapsed

FILE = 'owner-kind6-journey-v1.bin'
HEADER = struct.Struct('<6I')
ROW = struct.Struct('<101I')
OFFER, INSTALL, EXECUTE, PREPARE, SLICE = range(1, 6)
LAST_ROUTE = 15  # Includes the five initial-search routes in the PE32 trace.
MODE = {'profile': 0, 'shadow': 1, 'host': 2}
ACCEPTED = {'profile': {0}, 'shadow': {4, 9}, 'host': {6, 11}}


def read_rows(path, arm):
    with path.open('rb') as stream:
        data = stream.read(HEADER.size + 2048 * ROW.size + 1)
    if len(data) < HEADER.size:
        raise ValueError('Truncated kind 6 journey header')
    magic, version, stride, mode, count, dropped = HEADER.unpack_from(data)
    if (magic, version, stride, mode) != (0x314a364b, 1, ROW.size, MODE[arm]) or (
            count > 2048 or dropped or len(data) != HEADER.size + count * ROW.size):
        raise ValueError('Invalid or overflowing kind 6 journey trace')
    rows = []
    for values in ROW.iter_unpack(data[HEADER.size:]):
        (stage, world, tick, clock, owner, actor, kind, serial, route, target,
         risk, duration, value, budget_before, budget_after, result) = values[:16]
        if stage not in (OFFER, INSTALL, EXECUTE, PREPARE, SLICE) or owner >= 8 or kind >= 28 or route > LAST_ROUTE:
            raise ValueError('Invalid kind 6 journey row')
        rows.append(dict(stage=stage, world=world, tick=tick, clock=clock,
                         identity=(owner, actor, kind), serial=serial, route=route,
                         target=target, risk=risk, duration=duration, value=value,
                         budget=(budget_before, budget_after), result=result,
                         position=values[16:19], order=values[19:24],
                         new_order=values[24:29], features=values[29:]))
    return rows


def match(row):
    return row['target'], row['risk'], row['duration'], row['features']


def link(rows, arm):
    pending, installed, matched = {}, {}, []
    for number, row in enumerate(rows, 1):
        identity = row['identity']
        key = identity, row['serial']
        if row['stage'] == PREPARE:
            pending.pop(identity, None)
            if row['result']:
                pending[identity] = dict(prepare=number, offers=[], slices=[])
        elif row['stage'] == SLICE and identity in pending:
            pending[identity]['slices'].append((number, row['budget'], row['route']))
        elif row['stage'] == OFFER and identity in pending:
            pending[identity]['offers'].append((number, row))
        elif row['stage'] == INSTALL:
            sweep = pending.pop(identity, None)
            if sweep is None:
                continue
            choices = [(index, offer) for index, offer in sweep['offers'] if match(offer) == match(row)]
            if len(choices) == 1:
                index, offer = choices[0]
                if offer['route'] in ACCEPTED[arm] and row['tick'] >= offer['tick']:
                    installed[key] = dict(prepare=sweep['prepare'],
                                          slices=[item for item in sweep['slices'] if item[0] < index],
                                          offer=index, install=number, proposal=offer, installed=row, first=None)
        elif row['stage'] == EXECUTE and key in installed:
            chain = installed[key]
            if row['tick'] < chain['installed']['tick']:
                raise ValueError('Kind 6 execution precedes installation')
            previous = chain['first']
            outcome = None
            if row['order'][0] in (2, 3) and row['new_order'][0] == 0 and not row['result']:
                outcome = 'stop'
            elif (previous and row['world'] > previous[1]['world'] and
                  previous[1]['new_order'][0] in (2, 3) and row['order'] == previous[1]['new_order'] and
                  row['position'] != previous[1]['position']):
                outcome = 'movement'
            if outcome:
                matched.append(dict(prepare=chain['prepare'], slices=chain['slices'],
                                    offer=chain['offer'], install=chain['install'],
                                    execute=number, first_execute=previous[0] if previous else number,
                                    proposal=chain['proposal'], installed=chain['installed'],
                                    observed=row, outcome=outcome))
                del installed[key]
            else:
                chain['first'] = number, row
    return matched


def summon_links(journeys, complete, gameplay, *, require_score, require_cast, require_readiness):
    by_slot = {}
    births = {}
    for event in gameplay:
        if event[1] == 1:
            by_slot.setdefault(event[4], []).append(event)
            births[event[0]] = event
    answer = []
    for journey in journeys:
        proposal = journey['proposal']
        owner, actor, species = proposal['identity']
        candidates = [chain for chain in complete
                      if (chain['owner'], chain['creature'], chain['species']) == (owner, actor, species)
                      and chain['birth'] in births
                      and elapsed(proposal['clock'], births[chain['birth']][3]) < 0x80000000]
        if len(candidates) != 1:
            continue
        chain = candidates[0]
        birth = births[chain['birth']]
        end = elapsed(journey['observed']['clock'], birth[3])
        if (end >= 0x80000000 or
                (require_score and not chain['host_request']) or
                (require_cast and not chain['cast_request']) or
                (require_readiness and not chain['readiness_request'])):
            continue
        observed = (event for event in by_slot.get(actor, ())
                    if event[0] >= birth[0] and elapsed(event[3], birth[3]) <= end)
        if all(event[5:7] == (species, owner) and event[7] and signed(event[8]) > 0
               for event in observed) and birth[4] == actor:
            answer.append(dict(birth=birth[0], summon=chain, journey=journey))
    return answer
