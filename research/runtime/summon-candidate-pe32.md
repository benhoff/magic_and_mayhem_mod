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
