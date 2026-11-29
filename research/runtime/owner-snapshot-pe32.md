# PE32 owner snapshot refresh and swap

The pinned `nocd-40209ca7` owner scheduler calls `0x428e40` to refresh
its saved actor projection and `0x428f80` to exchange the saved and live
projections. The general-queue evaluator also calls the swap entry.
Both entries use the same `thiscall` brain pointer as the original.

The brain holds 125 physical slot records of `0x244` bytes from `+0xce`.
Refresh reads every slot, including inactive slots. It preserves the saved
sub-action at `+0x24`, while swap exchanges it with actor `+0x5fc`. Both
operations transfer the 28-byte record at the live route cursor and, when
it differs, the record at the previously saved cursor. They update the
cursors after the route records.

Swap calls the original `0x52a670` active-slot iterator before and after
the exchange. Each pass starts at the pool base. The first pass clears
occupancy with `0x5093e0`, and the second installs it with `0x509230`.
Actors with action 5 participate only when their sub-action is `0x13`.
The tile coordinates come from the actor position or its current route
record according to actor `+0x618`.

Set `MNM_OWNER_SNAPSHOT=1` with full RTS controls in a resident native-rendered
session. This setting is independent of `MNM_OWNER_SCHEDULER`. Use
`MNM_OWNER_SNAPSHOT_OBSERVE=1` for `owner-snapshot.bin`. Its `MNMOSN01` header
precedes six little-endian counters in the declaration order in
`owner_snapshot.h`. Both entry anchors must match before installation.
Unsupported calls forward to the original code.

The paired fixtures run 96 actor banks through refresh, swap, reverse swap,
and refresh again, under isolated i386 and through the packaged Wine DLL.
They compare the complete actor and brain buffers, ordered occupancy arguments,
iterator state and LastError, with the original active iterator and supplied
occupancy endpoints. Campaign behavior and performance remain unverified.

```sh
python3 -B tools/test-hostile-candidate-pe32.py --owner-snapshot \
  --original-root /path/to/main-checkout --output working/snapshot-validation \
  --report research/runtime/owner-snapshot-local.json \
  --wine-prefix working/snapshot-wineprefix
```
