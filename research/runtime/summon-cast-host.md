# Native kind 15 cast submission

`MNM_SUMMON_CAST_HOST=1` enables this handoff for the pinned resident Linux
ARM64 No-CD launch with full RTS controls. It can run with either the original
summon candidate or `MNM_SUMMON_SCORE_HOST=1`. The PE32 execution replacement
and this handoff use different execution paths and cannot be enabled together.

After the original lifetime callback at `0x442680` installs the winning task,
the adapter requests a host ticket bound to its World generation, owner, caster
slot, saved spell and saved wait. Preparation invalidates the previous ticket
for a reused task. The guest also checks the actor pool and World tick when it
uses a ticket. The channel holds only fixed-width values. The original lifetime
still snapshots the caster order and draws the random delay.

The original execution body checks readiness and mana, handles any mana item,
and resolves the fine-coordinate placement. Its placement paths converge at
`0x442e4f`. The adapter checks all 50 original bytes through the issued-latch
instruction before installing the jump. At that site the native worker builds a
single-cast intent from the installed winner and the resolved position. The
guest verifies the returned caster, spell, count and coordinates before issuing
one call to `0x57c6e0`. The engine resumes at `0x442e7a` to set the issued latch.
The original service owns mana debit and creature creation.

The guest reaches the original descriptor construction after an absent or
invalid ticket, a refused reply, or an 8 ms timeout. The fallback continues
after placement so it does not repeat readiness, inventory or placement calls.
Only the gameplay thread uses the channel. The host consumes each ticket once
and the channel caps the session at 256 install and submit requests. The guest
stops using the channel after a transport error or a timeout.

The native worker fixture exercises stale tickets, changed World, caster and
spell, exact XYZ words, and submission replay. The lineage observation records
the native submission request independently from any host-scored candidate.

## Quick Battle comparison

Both arms use the documented four-player map 2 Quick Battle with 200 mana,
800 health and control capacity 30. They enable the same checked native scoring
and use separate fresh battles. The `baseline` arm uses original descriptor
construction. The `host` arm requires an applied native cast request traced
through an original mana debit to a unique creature birth.

| Observation | PE32 submission | Native cast intent |
| --- | ---: | ---: |
| Advancing World updates | 659 | 662 |
| Matching host candidate scores | 64 | 64 |
| Native cast submissions | 0 | 16 |
| Complete mana debit and birth chains | 6 | 6 |

All 16 installed tickets and 16 submissions received exact matching replies.
Three native birth chains also had a host-scored candidate. Both arms observed
owner 2, caster 2, species 6 with a fixed-point mana debit of 4608, and owner 3,
caster 3, species 14 with a debit of 4352. The two runs used the same controls
DLL, Qt binary, scorer, prefix input hashes and 114 source fingerprints.
[Paired result](wizard-summon-cast-20261202-pair.json) ·
[PE32 arm](wizard-summon-cast-20261202-quick-baseline-final.json) ·
[Native arm](wizard-summon-cast-20261202-quick-host-final.json)

```sh
python3 -B tools/test-crowd-navigation-live.py --main-root /path/to/main-checkout \
  --output working/kind15-cast-host --report research/runtime/kind15-cast-host.json \
  --seconds 140 --measure-seconds 32 --arm original \
  --controller tools/navigation-scale-controller.py --summon-quick-battle \
  --summon-lineage host --summon-cast host
```

An identical saved battle with a summon birth, host placement ownership and
timing qualification remain open. The locally unavailable historical build
inventory leaves the formal whole-body comparison status pending. The pinned
No-CD build hash and the byte guard establish the live submission scope.
