# Host-native summon readiness

`MNM_SUMMON_READINESS_HOST=1` enables immediate mana readiness on the pinned
resident Linux ARM64 No-CD launch with full RTS controls. The adapter checks
the two original kind 15 calls at `0x44215c` (prepare) and `0x44270e` (execute)
and 112 bytes of the original readiness routine at `0x51e530`. It replaces
those two call displacements only. A private worker computes the one-cast
wait with the portable `wizardSpellWait` implementation.

The admitted branch requires a local World, a living caster in the active
pool, an allowed summon spell, and nonnegative fixed-point mana sufficient to
pay its cost. The cost must fit the signed fixed-point domain and the caster's
unsigned maximum. In that branch the original returns zero without inventory
or mana-production scans. The versioned channel carries the actor slot, owner,
spell, count, cost, maximum and current mana as fixed-width values. The guest
verifies the matching reply before using it. Up to 64 preparation and 128
execution replies can be applied in a session, with an 8 ms wait bound per
request. After a transport failure the channel is disabled for that session.

The original routine handles inventory, production, out-of-domain calls, and
unavailable replies. Mana item consumption, actual cast admission, debit and
creature creation still use the original services. `shadow` obtains the
eligible native result and compares it with the original call on the same
inputs. The original result controls gameplay in this mode.

The V2 summon lineage trace carries the readiness request on the same execute
visit that submits the spell. Its decoder also accepts the earlier V1 samples.
The original gameplay observations join the issued cast to a mana debit and
unique birth. [Original readiness branches](spell-readiness-pe32.md)

## Live results

The Quick Battle shadow run matched all 79 original readiness returns, with
64 preparation and 15 execution calls. The separate cast-submission worker
timed out once in this run and fell back to PE32. The readiness worker recorded
zero timeouts, refusals or disagreements. [Shadow evidence](wizard-summon-readiness-20261202-quick-shadow.json)

A fresh Quick Battle applied all 80 native replies. This covered 64
preparation and 16 execution calls with zero timeouts or refusals. Six casts
with applied readiness and native cast submission traced through an original
mana debit to a unique creature birth. Four also had a host-scored candidate.
For example, readiness request 40 preceded caster 1's species 15 cast, with
a debit of 1536 fixed-point units and a new creature in slot 14.
[Apply evidence](wizard-summon-readiness-20261202-quick-host.json)

The identical retained Griffin save advanced 928 World updates and produced
15 candidates and eight provisional winners. It produced no eligible
immediate readiness calls in the observed window.
[Griffin observation](wizard-summon-readiness-20261202-griffin-shadow.json)

The combined integration tree repeated both Quick Battle checks with the
same worker and controls DLL. The isolated shadow arm matched all 87 calls
across 662 advancing Worlds. The composed apply arm used all 88 replies
across 663 advancing Worlds, including 24 during execution, with zero
timeouts or refusals. Seven casts joined applied readiness and native cast
submission to a mana debit and a unique birth. Three also had a host-scored
candidate. [Combined shadow](wizard-summon-readiness-20261202-quick-shadow-combined.json) ·
[Combined apply](wizard-summon-readiness-20261202-quick-host-combined.json)

```sh
python3 -B tools/test-crowd-navigation-live.py --main-root /path/to/main-checkout \
  --output working/kind15-quick-ready --report research/runtime/kind15-quick-ready.json \
  --seconds 140 --measure-seconds 32 --arm original \
  --controller tools/navigation-scale-controller.py --summon-quick-battle \
  --summon-lineage host --summon-cast host --summon-readiness host
```
