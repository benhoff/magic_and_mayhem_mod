"""Bounded outcome accounting: command appends alone never establish recovery."""
from collections import Counter


def summarize(navigation, yielding, gameplay):
    if navigation.get('completed') is False:
        raise ValueError('An unfinished navigation prefix cannot establish recovery')
    groups={}
    for row in navigation['rows']:
        if row['kind']=='plan':groups.setdefault((row['session'],row['order']),{})[row['slot']]=row
    candidates=[]
    for row in navigation['rows']:
        peer=row.get('occupant')
        group=groups.get((row['session'],row['order']),{})
        if (row.get('contact')=='occupied' and peer and peer['idle'] and
                peer['owner']==row['owner'] and peer['slot'] not in group):
            candidates.append(row)
    recoveries=[]
    for event in yielding['rows']:
        if event['event']!='appended':continue
        prior=[r for r in candidates if (r['session'],r['order'],r['slot'])==
               (event['session'],event['order'],event['mover']) and r['tick']<=event['tick'] and
               r['occupant']['slot']==event['blocker'] and r['occupant']['generation']==event['generation'] and
               r['occupant']['position']==event['previous']]
        resumed=[r for r in navigation['rows'] if r['kind']=='sample' and
                 (r['session'],r['order'],r['slot'])==(event['session'],event['order'],event['mover']) and
                 r['tick']>event['tick'] and r['outcome'] in ('moved','arrived')]
        # GP and a version2 yield event use the same original process clock.
        # Legacy events without that clock retain their append identity only.
        clock=event.get('clock_ms');goal_samples=[]
        if clock is not None:
            before=[r for r in gameplay if r[1]==1 and r[4]==event['blocker'] and
                    (clock-r[3])%2**32<=30000]
            anchor=before[-1] if before else None
            anchored=bool(anchor and anchor[7] and 0<anchor[8]<2**31 and
                anchor[6]==event['owner'] and 0<anchor[5]<24 and list(anchor[9:12])==event['previous'])
            for row in gameplay:
                if not anchored:break
                if row[1]!=1 or row[4]!=event['blocker']:continue
                after=(row[3]-clock)%2**32
                if after>30000:continue
                if not row[7] or not 0<row[8]<2**31 or row[6]!=event['owner'] or row[5]!=anchor[5]:
                    break  # Death, reuse or owner change cannot complete this witness.
                if list(row[9:12])==event['goal']:goal_samples.append(row[0])
        recoveries.append(dict(session=event['session'],order=event['order'],mover=event['mover'],
            blocker=event['blocker'],tick=event['tick'],candidate_contact=bool(prior),
            mover_resumed=bool(resumed),blocker_goal_samples=goal_samples,
            verified=bool(prior and resumed and goal_samples)))
    return dict(plan_results=navigation['plan_results'],observations=navigation['observations'],
        idle_outside_group_contacts=len(candidates),
        candidate_pairs=[dict(session=s,order=o,mover=m,blocker=b,samples=n) for (s,o,m,b),n in
            sorted(Counter((r['session'],r['order'],r['slot'],r['occupant']['slot']) for r in candidates).items())],
        yield_events=yielding['events'],recoveries=recoveries,
        movement_recovery_verified=any(r['verified'] for r in recoveries),
        scope='Completed bounded traces and sampled GP poses only. A candidate contact is not a full idle-eligibility or causal-blockage proof. Recovery requires a verified append, a matching prior idle outsider, later mover progress and the blocker at its proposed goal on the same process clock within30seconds. No whole-session, general deadlock, performance or gameplay-equivalence claim.')
