# Campaign dialogue skip

The native shell has a **Skip dialogue** toolbar button. **F12** in the game
requests the same action and remains available in fullscreen. One request
advances the current linked conversation; it records no seen-history or setting.
Clicking outside a conversation does not arm a later skip.

This is an intentional convenience policy, not reconstructed baseline behavior.
The widget requests a semantic action from the input adapter, which sends one
targeted F12 press/release through the existing Windows keyboard path. There is
no new shared-memory layout or host pointer crossing the wire.

On the hash-pinned No-CD build, the guarded World key slot at `0x5c5dec`
normally points to `0x46c070`. The adapter handles F12 only for the owning
campaign World (`0x6cbb78`, vtable `0x5c5dd8`, context 0/5), outside the console.
Other input forwards to the original handler. Repeated keydown and key release
cannot restart or extend a skip.

Speech object `0x6c4838` supplies active `+0x21`, closing `+0x22`, ready
`+0x23`, and callback event `+0x40`. The original Return branch at
`0x46c47f..0x46c4b5` checks active/ready and invokes `0x574980`. That original
function destroys/frees its speech object and invokes its script callback.
Original `0x574390` sets closing and clears ready; `0x574410` eventually
performs normal retirement. The new policy calls the same original completion
function at most once per distinct ready event after an ordinary World tick.
It lets the original script schedule the next speech, and cancels before/after
ticks on closing or inactivity. Loss of ownership, 30 seconds, or 128 pages
also ends the request. No script event is directly marked complete, and no
simulation ticks or mana/health values are invented.

## Checks and limits

The native policy controls cover a linked sequence, repeated event IDs, delayed
readiness, later-conversation isolation, ownership loss, bounds, and uptime wrap.
The [final original reference](campaign-dialogue-skip-reference-20261125-compatible.json)
executes the original x86 completion and close bodies with the original thiscall
ABI under FEX. OS calls, allocation dependencies, and the script callback are
supplied. It checks three speech completions, destruction/free, closing,
later-conversation isolation, forwarding, and LastError preservation. The same
fixture cross-builds as PE32; the successful execution is an isolated Linux x86
reference, not a Wine or live-game result.

The shell and menu observer build with Clang. The actual Qt/X11 input controls
pass at normal and high DPI, including the button's single F12 pair and refusal
while suspended/detached. Full live campaign progression, original script
scheduling across every dialogue type, tutorial commands, and native/original
presentation equivalence remain pending. These checks add no recovered function
census mapping or original replacement credit.

Wine reference attempts 01–03 remain failed observations: sandbox VM admission,
mismatched Wine/server startup, then a loader refusal. Attempt04 is an earlier
passing isolated x86 reference; the final report binds the simplified producer.
The [native checks](campaign-dialogue-skip-native-checks-20261125.json) retain
the exact native test log and build identities. Old linked evidence retains its
original fingerprints and historical statuses; changed shared source paths do
not renew those results.

```sh
python3 -B tools/test-campaign-dialogue-skip.py \
  --executable /path/to/hash-pinned/Chaos.exe \
  --report research/runtime/<new-immutable-result>.json --muvm
cmake --build working/build/qt-shell --target mnm-qt-shell qt-input-test --parallel 4
ctest --test-dir working/build/qt-shell -R '^qt-shell-input' --output-on-failure
```

The RTS controls and menu adapters both use the World key slot. Each now exports
its exact versioned thiscall callback (`MenuWorldKeyV1` /
`RtsControlsWorldKeyV1`), recognizes only the original entry or that named peer,
and retains the previous callback for forwarding. This supports either load
order and refuses unknown hooks. A one-time installation guard prevents a
second initialization from creating a forwarding cycle. No function pointer
crosses a process or wire channel. The compatibility reference checks both
peer-admission directions, non-F12 forwarding, F12 interception, unknown-hook
refusal and repeat-install refusal. The complete existing synthetic RTS fixture
passes108checks; public load-order observation remains a live validation gap.
