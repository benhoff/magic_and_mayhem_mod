# Kind 15 summon candidate enumeration in PE32

The pinned No-CD callback at `0x4422a0` processes one prepared summon choice
per call. Preparation at `0x4420d0` supplies the caster, species and wait pairs,
the cursor, and the four scoring inputs. The callback returns exhaustion when
the cursor reaches the count or the supplied tick exceeds the signed deadline.
It admits a tick equal to the deadline. A candidate writes its species and wait
back to the task and debits two units from the operation budget.

The PE32 bridge hooks the six-byte conditional jump at `0x4422df`, after the
engine constructs its temporary actor and installs its exception frame. The
engine still describes the temporary actor, loads its species profile, produces
the base score, and runs the final spell-readiness and score adjustment. The
PE32 code applies the caster capacity adjustment, the friendly group's species
balance and one penalty for a visible living hostile actor of the same species.
It passes the original 55.0 stack input to the final scorer.
It retains the original x87 precision and clamp order. The stock continuations
at `0x442606` and `0x44262d` advance the cursor on success and destroy the
temporary actor on both paths. Preparation, winner save and summon execution
retain their original callbacks.

Set `MNM_SUMMON_CANDIDATE=1` with full RTS controls in a resident native-render
session. Add `MNM_SUMMON_CANDIDATE_OBSERVE=1` to write `summon-candidate.bin`,
whose `MNMSMC01` header precedes four little-endian counters for emitted
candidates, exhaustion, forwarding and enemy penalties. Site byte mismatch
disables installation. Unsupported inputs and world or x87 modes follow the
stock branch.

The fixture pairs successive stock and native calls under i386, and repeats
them with the packaged PE32 DLL under Wine. It uses the original source
iteration, hostility check and callback continuations, with supplied actor
lifetime, profile and score endpoints. It checks callback return, cursor and
budget, score bits, endpoint argument order, x87 control and stack depth, and
exception-frame restoration. The comparison also exercises deadline equality
and expiry, loader failures and guarded forwarding.

```sh
python3 -B tools/test-hostile-candidate-pe32.py --summon-candidate \
  --original-root /path/to/main-checkout --output working/summon-validation \
  --report research/runtime/summon-candidate-pe32-local.json \
  --wine-prefix working/summon-wineprefix
```

Use a fresh output path and an owned initialized Wine prefix. The evidence
anchors the original entry, detour site, continuations and scoring constants.
The archived inventory needed for a formal inventory link is unavailable
locally. Campaign behavior and performance remain unverified.

## Host score handoff

On the pinned ARM64 Linux resident campaign, enable the checked host worker with
full RTS controls and the existing candidate adapter.

```sh
MNM_RTS_CONTROLS=1 MNM_SUMMON_CANDIDATE=1 MNM_SUMMON_SCORE_HOST=1 ./run-native.sh
```

The worker uses the same portable scoring helpers as the kind 15 model. It
receives the binary32 score after capacity adjustment, the prepared choice
count, friendly roster counts and the visible hostile species flag. It applies
the group balance and single hostile penalty in that order. The guest computes
its x87 reference and accepts only matching binary32 words. PE32 owns profile
loading, enumeration, the final scorer, winner selection and cast submission.
The reference keeps the original floating-point side effects.

The session channel offers up to 64 candidates, one at a time. The guest stops
offering after an 8 ms timeout, channel write failure or score disagreement.
The existing PE32 score is available on all such paths. The channel retains
request, reply, applied, refused, timeout and disagreement counts and the last
applied species. The ARM64 worker is explicitly enabled for this pilot.

Use `--summon-score-host` with the existing `--summon-candidate` Wine fixture to
exercise the packaged DLL and host worker while comparing the original candidate
state, budget and callbacks. The saved-battle probe accepts `--summon-score-host`
in full-controls mode with the ordinary-input hostile observation controller.
It requires a positive applied count through a normally retired campaign.
Winner installation and creation attribution require separate observations.

The packaged DLL with native ARM64 Wine applied all 64 host replies, with zero
refusals, timeouts or disagreements. The fixture matched the original across
1,792 successive slices in Wine and separately on i386. The original actor
lifetime, profile and scoring endpoints are supplied as in the existing
fixture. A private microVM file-cache probe found that shared mappings and
buffered reads can miss the reply deadline across kernels. The native Wine
comparison uses the same kernel for the game and worker.
[Paired fixture and exact binaries](summon-host-native-wine-20261202.json)

A private Griffin campaign replay advanced 645 observed World updates and shut
down normally. Ten candidates applied host scores. One missed the deadline and
used the PE32 score. There were zero refusals, disagreements or candidate
forwards. The trace recorded 15 other casts. A summon winner and creature spawn
remain unobserved.
[Saved campaign replay](summon-host-griffin-observation-20261202.json) ·
[Spell trace](summon-host-griffin-observation-20261202-artifact-18.bin)

The same opt-in score worker also supports the pinned local single-player
Quick Battle World. Two host-scored winners were linked to mana-debited casts
and new living creatures there. [Summon lineage](summon-lineage.md)
