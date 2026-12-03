# Portable campaign planner task methods

The C++17 library `mnm-original-creature-ai` exposes 264 methods from the
No-CD planner as typed functions over logical IDs, coordinates, feature
vectors and caller-supplied World services.

The addresses identify only No-CD `Chaos.exe` SHA-256
`40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168`.
The [initial comparison](portable-campaign-task-check-20261201.json) and
[continuation comparison](portable-campaign-continuation-check-20261201.json)
[retreat and guard comparison](portable-campaign-defence-check-20261201.json),
[interaction and general queue comparison](portable-campaign-interaction-check-20261202.json),
[Cure and Magic Sphere comparison](portable-campaign-wizard-check-20261202.json),
[spells 78 and 84 comparison](portable-campaign-status-check-20261202.json),
[spells 74 and 85 comparison](portable-campaign-effects-combined-check-20261202.json),
[spells 79 and 42 comparison](portable-campaign-enchant-check-20261202.json),
[Excalibur and Haste comparison](portable-campaign-movement-check-20261202.json),
[mana planning comparison](portable-campaign-mana-check-20261202.json),
[Magic Mist and Terror comparison](portable-campaign-area-check-20261202.json),
[Earthbind and Levitate comparison](portable-campaign-ground-check-20261202.json),
[Gorgon Stare and Subversion comparison](portable-campaign-control-pair-check-20261202.json),
[Bury and Disenchant comparison](portable-campaign-terrain-spells-check-20261202.json),
[Storm Lightning and Meteor Shower comparison](portable-campaign-bombardment-check-20261202.json),
[Guardian and Totem of Life comparison](portable-campaign-summon-effects-check-20261202.json)
[Totem of Fear and Lorelei comparison](portable-campaign-totem-lorelei-check-20261202.json),
[Fireball and Chain Lightning comparison](portable-campaign-bolts-check-20261202.json),
[Pestilence and Judgement comparison](portable-campaign-area-damage-check-20261202.json),
[Fire and Super Fireball comparison](portable-campaign-fire-spells-check-20261202.json),
[Sloth and Tornado comparison](portable-campaign-sloth-tornado-check-20261202.json),
[Gooey Blob and Tangle Vine comparison](portable-campaign-entangling-check-20261202.json),
[Lure and Illusion comparison](portable-campaign-utility-check-20261202.json),
[Spying Eye and Raise Dead comparison](portable-campaign-summoning-check-20261202.json),
and [final 24-method comparison](portable-campaign-final-recheck-20261203.json)
pin the entry bytes and reviewed body ranges. The current whole-image inventory
payload is unavailable locally. The retained 277-entry task-source census
and the catalog account for 268 entries with source implementations. The
nine remaining entries are return-only bodies.

| Kind | Method | Original | Portable behavior |
| --- | --- | --- | --- |
| 8 | Prepare | `0x4343b0` | Check enabled ordinary root, assigned/ready members and commander. Distress applies only when the source contains a wizard. Order cells by distance with the original CRT tie permutation, reset the index, acquire observations and context, and set the deadline. |
| 8 | Save winner | `0x4269b0` | Copy cell, XYZ, risk, duration and feature words out of scratch. |
| 8 | Execute | `0x435ac0` | Debit eight, handle the lost cell and group risk, check commander and source readiness, then choose the nearest observation and preferred actor. Compute formation assignments or the spread around the saved cell before emitting orders. |
| 9 | Prepare | `0x436900` | Apply ordinary-root, cell or singleton, readiness, wizard-presence and commander gates. Establish the actor cursor, context and deadline. |
| 9 | Save winner | `0x426dc0` | Copy selected actor source, effect, risk, duration and feature words. |
| 9 | Execute | `0x437680` | Debit eight, resolve the leader from the winning source, check risk, commander and effect activity, then visit the task's current source. The leader targets the effect and eligible followers outside the inclusive distance-five test target the leader. |
| 13 | Prepare | `0x43b3f0` | Apply ordinary-root, cell or singleton, readiness and commander gates. Record wizard presence on successful preparation. |
| 13 | Save winner | `0x427f40` | Copy selected source, effect, risk, duration and feature words. |
| 13 | Install lifetime | `0x43c390` | Register the saved feature vector, retain the returned registration identity, and return the saved duration. |
| 15 | Prepare summon | `0x4420d0` | Check the singleton source, caster capacity and success ratio. Query readiness for each spell in order and retain finite waits for nonzero species below 22 or species 23. For a nonempty batch, supply the six original weighted features to the population scorer, set the deadline, and reset the candidate cursor. |
| 13 | Next candidate | `0x43b4c0` | Select an actor and eligible effect, resume the regional search with a per-probe limit of 20, account for the budget refund, and assemble travel, risk, health and terrain features for scoring. |
| 13 | Execute | `0x43c3c0` | Use the saved source and effect to resolve the active leader, apply risk and effect checks, and issue the effect and follower orders. |
| 9 | Next candidate | `0x4369d0` | Traverse eligible free wizards, select the nearest qualifying item, resume the regional probe with a limit of 150, and score features for the retained item and actor. |
| 9 | Install lifetime | `0x437650` | Register the winning feature vector for kind 9, remember the registration identity, and return the saved duration. |
| 8 | Next candidate | `0x434500` | Step through prepared cells, evaluate spell coverage and existing assignments, resume member probes with a per-probe limit of 150, and aggregate travel, danger, risk and observation context before scoring. |
| 8 | Install lifetime | `0x435a90` | Register the winning feature vector for kind 8, remember the registration identity, and return the saved duration. |
| 15 | Next candidate | `0x4422a0` | Step through prepared spells before the deadline, debit the candidate charge, and apply capacity, friendly species and visible hostile adjustments before the final score. |
| 15 | Save winner | `0x442660` | Preserve the selected spell and readiness wait across later scratch writes. |
| 15 | Install lifetime | `0x442680` | Capture the caster's five order words, clear the issued latch, and convert the saved wait plus the fixed and random delays to a lifetime. |
| 15 | Execute | `0x4426d0` | Check readiness and mana, attempt ordered hostile positions and terrain adjustment, and record the issued latch after cast submission. |
| 12 | Prepare retreat | `0x439e80` | Apply root, assignment and readiness gates. Use commander distress, wizard outcome ratios and the maximum member danger to decide whether to start. Store the source cursor, context and deadline. |
| 12 | Next candidate | `0x43a000` | Resume up to three levels of movement-admitted regional links. Rank destinations by danger and the original equal-risk distance rule, then resume each member's capped route probe and assemble the 71 model inputs. |
| 12 | Save winner | `0x427b30` | Save the destination, risk, duration and feature words independently of candidate scratch. |
| 12 | Install lifetime | `0x43b260` | Register the winning kind 12 features, retain the registration identity, and return the saved duration. |
| 12 | Execute retreat | `0x43b290` | Debit eight, stop a group on risk refusal, and honor the commander gate, competing task and movement lock before issuing the saved destination. |
| 14 | Prepare commander guard | `0x43c610` | Check root and commander region, consume the wizard override, and suppress competing same-owner guard assignments unless the source already claims the guard. Acquire observation and feature context. |
| 14 | Next candidate | `0x43c800` | Probe to the commander's current region with a limit of 20 per member. Retain the first nearest observation below squared distance 100, score the 73 ordered features, and publish one candidate per preparation. |
| 14 | Save winner | `0x428350` | Save the risk, duration and features. The guarded commander remains in preparation state. |
| 14 | Install lifetime | `0x43d410` | Register the winning kind 14 features, retain the registration identity, and return the saved duration. |
| 14 | Execute commander guard | `0x43d440` | Check the installed flag and commander, refresh the nearest observation, then issue ordered formation commands or close ranks around the commander. Keep already queued move goals inside the inclusive distance-five test. |
| 5 | Create evaluator | `0x422fc0` | Create a fresh interaction evaluator with its own candidate and winner state. Report allocation refusal to the installer. |
| 5 | Prepare interaction | `0x4408e0` | Check the planner disable flag and ordinary root. Find a source member marked for interactions and save the fresh source cursor. |
| 5 | Next candidate | `0x440960` | Use the first matching actor binding, resolve the four target modes, and resume the regional probe from the actor to the destination. Preserve the count debit, miss and success caps, and unsigned travel duration. |
| 5 | Save winner | `0x4415e0` | Save the destination, duration, interaction, actor and the actor's source independently of scratch. |
| 5 | Install lifetime | `0x441600` | Check the saved actor source, mark or move the actor, update interaction state, and derive the lifetime from travel, motion and configured delays. |
| 5 | Execute interaction | `0x441770` | Advance the delay counters, resolve moving goals, issue item effects or movement, and visit current task-group followers every twenty World ticks. |
| 5 | Expire interaction | `0x442040` | Reset the interaction and restore its countdown defaults unless it already completed. |
| Shared | Complete interaction | `0x564d60` | Keep pending countdowns active, decrement finite repeats, reset repeatable records, and publish the pending notification on completion. |
| Shared | Evaluate general queue | `0x421f70` | Select kinds 5, 12 and 14 in stock order, retain the active stage on count yield, and save, install and clean up a successful proposal. |
| Shared | Install chosen evaluator | `0x4289e0` | Bind the source and register by serial before lifetime initialization, record owner and expiry state, then advance the serial and request a fresh evaluator. |
| 21 | Create Cure evaluator | `0x41bbf0` | Allocate fresh kind 21 state with separate candidate, winner and execution fields. |
| 21 | Prepare Cure | `0x446150` | Check the singleton source and finite spell availability. Choose the caster's ally list and retain its iterator and deadline. |
| 21 | Next Cure candidate | `0x446210` | Scan eligible allies. Check injury, urgency and cast positioning. Prefer an endangered wizard and apply the original feature order, capped healing, recent damage and priority contribution. |
| 21 | Save Cure winner | `0x4465f0` | Keep the selected target across later scans. |
| 21 | Install Cure lifetime | `0x446600` | Clear the cast latch. Add five ticks and the propagation or height estimate to the spell wait. |
| 38 | Create Magic Sphere evaluator | `0x41c880` | Allocate fresh kind 38 state with separate stand search, winner and saved command. |
| 38 | Prepare Magic Sphere | `0x44a3e0` | Check the singleton source and finite wait. Collect visible opponents in the caster's region, begin traversal and obtain the opposition context. |
| 38 | Next Magic Sphere candidate | `0x44a500` | Retain the stand probe across budget yields, bound projectile prediction, reject self-hits and accumulate collateral damage and wizard hits before the ordered scoring calls. |
| 38 | Save Magic Sphere winner | `0x44aca0` | Copy the target, stand coordinates and travel estimate out of scratch. |
| 38 | Install Magic Sphere lifetime | `0x44acc0` | Save the current command, clear the cast latch and move to the chosen stand. Add flight time to the greater of spell wait and travel plus rotation. |
| 43 | Create spell 78 evaluator | `0x41e530` | Create fresh ally-target evaluation and execution state. |
| 43 | Prepare spell 78 | `0x4501f0` | Admit the singleton caster, check finite readiness, and retain the ally list, cursor and deadline. |
| 43 | Next spell 78 candidate | `0x4502b0` | Skip blocked or treated allies, check cast positioning, and apply the wizard score seed, ordered target features and area features. |
| 43 | Save spell 78 winner | `0x450720` | Copy the selected ally independently of the next iteration. |
| 43 | Install spell 78 lifetime | `0x450730` | Install the saved target, clear the issued latch, and add the configured height delay and spell wait. |
| 48 | Create spell 84 evaluator | `0x41e7a0` | Create fresh ally-target evaluation and execution state with the spell 84 identity. |
| 48 | Prepare spell 84 | `0x4508b0` | Retain the ally scan only for a singleton caster with finite spell 84 readiness. |
| 48 | Next spell 84 candidate | `0x450970` | Check the additional profile, stance and overhead-tile gates. Apply the self-target seed and distinct weighted target and area features. |
| 48 | Save spell 84 winner | `0x450e80` | Copy the selected actor out of candidate scratch. |
| 48 | Install spell 84 lifetime | `0x450e90` | Install the saved actor and clear the issued latch before computing the height and readiness lifetime. |
| 39 | Create spell 74 evaluator | `0x41e050` | Create fresh ally-target evaluation and execution state. |
| 39 | Prepare spell 74 | `0x44f3a0` | Admit a singleton caster with finite readiness and retain the ally list, cursor and deadline. |
| 39 | Next spell 74 candidate | `0x44f460` | Check defense status, target admission and positioning. Run target features even for an empty local context and advance past targets with no opponents in range. |
| 39 | Save spell 74 winner | `0x44f8d0` | Keep the selected ally across further scan visits. |
| 39 | Install spell 74 lifetime | `0x44f8e0` | Clear the issued latch and add eight ticks and propagation or height delay to the spell wait. |
| 51 | Create spell 85 evaluator | `0x420ac0` | Create fresh ally-target evaluation state with the spell 85 identity. |
| 51 | Prepare spell 85 | `0x45b5d0` | Gate a singleton caster on finite spell 85 readiness and begin scanning its allies. |
| 51 | Next spell 85 candidate | `0x45b690` | Check stance and recheck the active effect after positioning. Add the regional metric and target features, then use area features when the target context is empty. |
| 51 | Save spell 85 winner | `0x45bb00` | Copy the selected actor independently of the next candidate. |
| 51 | Install spell 85 lifetime | `0x45bb10` | Clear the issued latch and combine readiness, five fixed ticks and the selected actor's height estimate. |
| 44 | Create Lucifer’s Farewell evaluator | `0x41cc70` | Allocate fresh candidate, winner and execution state for spell 79. |
| 44 | Prepare spell 79 | `0x44bca0` | Admit a singleton caster with finite readiness and retain the ordinary ally list, cursor and deadline. |
| 44 | Next spell 79 candidate | `0x44bd40` | Check target status and positioning. Predict collateral with wrapped distance, defense and relation, then score positive net damage. |
| 44 | Save spell 79 winner | `0x44c460` | Copy the chosen ally across subsequent scan visits. |
| 44 | Install spell 79 lifetime | `0x44c470` | Install the saved target and add five ticks and propagation or height delay to the wait. |
| 52 | Create Blood Lust evaluator | `0x421230` | Allocate fresh candidate, winner and execution state for spell 42. |
| 52 | Prepare spell 42 | `0x45ca80` | Check the singleton caster and finite wait, choose the ally list from caster state and begin its scan. |
| 52 | Next spell 42 candidate | `0x45cb40` | Check target status and positioning, seed from durations or the active kind-6 task, then score target and regional features. |
| 52 | Save spell 42 winner | `0x45d1b0` | Keep the selected actor independently of candidate scratch. |
| 52 | Install spell 42 lifetime | `0x45d1c0` | Clear the cast latch and add five ticks and the selected propagation or height delay to readiness. |
| 47 | Create Excalibur evaluator | `0x41e2c0` | Allocate fresh actor-target scan, winner and execution state for spell 83. |
| 47 | Prepare Excalibur | `0x44faf0` | Require a singleton source and finite readiness, then begin the selected ally scan. |
| 47 | Next Excalibur candidate | `0x44fbb0` | Check motion, treatment and cast positioning. Score target context and nearby opponents independently. |
| 47 | Save Excalibur winner | `0x450040` | Keep the selected actor across later scans. |
| 47 | Install Excalibur lifetime | `0x450050` | Install the saved target and combine readiness, five ticks and the configured mode-3 height delay. |
| 53 | Create Haste evaluator | `0x421480` | Allocate fresh spell 82 state with an empty movement order. |
| 53 | Prepare Haste | `0x45d3e0` | Read the first source member and current move order. Check movement, the singleton root and finite readiness. |
| 53 | Next Haste candidate | `0x45d4d0` | Rank a long move once. Add task, urgency, opponent and excess-distance inputs before scoring. |
| 53 | Install Haste lifetime | `0x45d790` | Clear the issued latch and add propagation or height delay to readiness and five fixed ticks. |
| 53 | Execute Haste | `0x45d880` | Recheck active status, readiness, mana and the latest movement order. Cast on the wizard once. |
| 30 | Create Unsummon evaluator | `0x41ee00` | Allocate fresh score, candidate, winner and cast state for spell 60. |
| 30 | Prepare Unsummon | `0x4524d0` | Require the singleton root, finite readiness and mana below half capacity. Begin the ordinary ally scan and collect nearby observations. |
| 30 | Next Unsummon candidate | `0x4526d0` | Cache the mana and area score. Apply actor and task exclusions, wrapped distance and the order-6 score adjustment. |
| 30 | Save Unsummon winner | `0x4529b0` | Retain the selected ally across later candidate visits. |
| 30 | Install Unsummon lifetime | `0x4529c0` | Clear the cast latch and add five ticks and the saved target's height estimate to readiness. |
| 30 | Execute Unsummon | `0x452a10` | Wait for readiness while the chosen ally is alive and submit one cast. |
| 59 | Create mana reserve evaluator | `0x41c660` | Allocate fresh eligibility and caster state for the reserve assessment. |
| 59 | Prepare mana reserve evaluation | `0x44a0a0` | Check the source wizard, blocking status and mana capacity, then query the stock list and contexts. |
| 59 | Evaluate mana reserves | `0x44a160` | Score owned mana production, 42 inventory slots, reserve percentage and penalties. Consume one count and the prepared visit. |
| 59 | Install mana reserve lifetime | `0x44a3c0` | Return the stock forty-tick lifetime. |
| 42 | Prepare Magic Mist | `0x454250` | Check the singleton caster and readiness, then begin the nearby opponent scan. |
| 42 | Next Magic Mist candidate | `0x454350` | Refuse blocked columns, search for a castable aim and stand, and score the affected opponents alongside local allies or the caster context. |
| 42 | Save Magic Mist winner | `0x454970` | Copy the aim, stand and travel time from the scored probe. |
| 42 | Install Magic Mist lifetime | `0x454990` | Save the current order, send the caster to the winning stand, and allow for travel, rotation and readiness. |
| 42 | Execute Magic Mist | `0x454a80` | Wait for readiness and the stand, request mana when short, cast at the adjusted fine coordinates and restore the saved order. |
| 41 | Prepare Terror | `0x454cc0` | Check the singleton caster and readiness, then collect nearby opponents and an allied list with radius six. |
| 41 | Next Terror candidate | `0x454e10` | Skip wizards and excluded targets, resume the stand search, and score the affected opponents, nearby allies, distance and pressure. |
| 41 | Save Terror winner | `0x455440` | Copy the aim, stand and travel time from the scored probe. |
| 41 | Install Terror lifetime | `0x455460` | Save the current order, send the caster to the winning stand, and allow for travel, rotation and readiness. |
| 41 | Execute Terror | `0x455550` | Wait for readiness and the stand, request mana when short, cast at the adjusted fine coordinates and restore the saved order. |
| 23 | Prepare Earthbind | `0x44d000` | Admit the singleton caster, check readiness, and retain nearby opponents and the owner's secondary context. |
| 23 | Next Earthbind candidate | `0x44d120` | Admit airborne targets and stance 15, resume the stand search, and rank projected fall damage and ordered target and owner context features. |
| 23 | Save Earthbind winner | `0x44d590` | Copy the target, stand and travel estimate independently of the current scan. |
| 23 | Install Earthbind lifetime | `0x44d5b0` | Save the caster's order and start movement. Include rotation, travel, readiness and flight time to the target's center. |
| 23 | Execute Earthbind | `0x44d760` | Restore the saved order and retire if the target dies. Otherwise wait for readiness and the stand, then cast and restore the order once. |
| 45 | Prepare Levitate | `0x44c6a0` | Admit the singleton caster, check readiness, and begin the nearby opponent scan. |
| 45 | Next Levitate candidate | `0x44c7a0` | Refuse wizards, excluded targets and blocked overhead tiles. Resume the stand search and rank capped fall damage, local features and caster pressure. |
| 45 | Save Levitate winner | `0x44cd10` | Copy the target, stand and travel estimate independently of the current scan. |
| 45 | Install Levitate lifetime | `0x44cd30` | Save the caster's order and start movement. Include rotation, travel, readiness and the height-dependent delay. |
| 45 | Execute Levitate | `0x44ce50` | Wait for readiness and the stand, require a live target, then cast and restore the order once. |
| 24 | Prepare Gorgon Stare | `0x4455f0` | Check the singleton caster and finite readiness, then retain the nearby scan and the owner context. |
| 24 | Next Gorgon Stare candidate | `0x445700` | Skip petrified targets, resume the stand search, and score airborne targets, damage supported by nearby actors or spell 72, and distance. |
| 24 | Save Gorgon Stare winner | `0x445cb0` | Keep the chosen target, stand and travel estimate across candidate visits. |
| 24 | Install Gorgon Stare lifetime | `0x445cd0` | Save the order, start movement, and combine travel, rotation, readiness, flight and two propagation stages. |
| 24 | Execute Gorgon Stare | `0x445f20` | Restore the previous order and retire when the target is dead or petrified. Otherwise wait for the stand, admit and submit one cast, then restore the order. |
| 27 | Prepare Subversion | `0x44b080` | Check readiness and conversion capacity, then retain the enemy scan and a score from the two owner contexts. |
| 27 | Next Subversion candidate | `0x44b260` | Skip wizards, resume the stand search, and debit one count before scoring resistance, status bonuses, distance and low mana. |
| 27 | Save Subversion winner | `0x44b8c0` | Keep the chosen target, stand and travel estimate across candidate visits. |
| 27 | Install Subversion lifetime | `0x44b8e0` | Save the order, start movement, and add flight and 15 fixed ticks to the greater of readiness and movement time. |
| 27 | Execute Subversion | `0x44ba90` | Restore the previous order and retire if the target dies. Otherwise wait for the stand, admit and submit one cast, then restore the order. |
| 20 | Prepare Bury | `0x455790` | Check the singleton caster and finite readiness, then retain the nearby observations and the filtered owner context. |
| 20 | Next Bury candidate | `0x4558b0` | Resume the wrapped aim and stand search, then score anticipated damage to ordinary opponents and allies. |
| 20 | Save Bury winner | `0x456400` | Keep the aim, stand and travel estimate across candidate visits. |
| 20 | Install Bury lifetime | `0x456420` | Save the previous order, start movement and add 50 ticks to the greater of readiness and movement time. |
| 20 | Execute Bury | `0x456510` | Wait for admissible casting, submit one terrain-adjusted cast and restore the previous order. |
| 22 | Prepare Disenchant | `0x4570a0` | Check the singleton caster and finite readiness, then retain the nearby observations and the filtered owner context. |
| 22 | Next Disenchant candidate | `0x4571c0` | Resume the wrapped aim and stand search. Score health, statuses and allied removals, and require a positive impact. |
| 22 | Save Disenchant winner | `0x458050` | Keep the aim, stand and travel estimate across candidate visits. |
| 22 | Install Disenchant lifetime | `0x458070` | Save the previous order, start movement and add 60 ticks to the greater of readiness and movement time. |
| 22 | Execute Disenchant | `0x458160` | Submit one terrain-adjusted cast, clear the Disenchant counter, then restore the previous order. |
| 50 | Prepare Storm Lightning | `0x447350` | Admit the singleton caster, check readiness and prepare the owner’s observation cursor and effect snapshot. |
| 50 | Next Storm Lightning candidate | `0x4474d0` | Visit observed hostile effects before regional targets, avoid active storms and score expected impact and actor stances. |
| 50 | Save Storm Lightning winner | `0x447f30` | Save the three aim coordinates independently of subsequent scans. |
| 50 | Install Storm Lightning lifetime | `0x447f50` | Clear the cast latch and add ten ticks to readiness. |
| 50 | Execute Storm Lightning | `0x447f70` | Wait for readiness and mana, check the current casting position and cast once at the saved cell center. |
| 18 | Prepare Meteor Shower | `0x4480b0` | Admit the singleton caster, check readiness and prepare the owner’s observation cursor and effect snapshot. |
| 18 | Next Meteor Shower candidate | `0x448230` | Avoid active meteors, score structures and regions, and apply Meteor Shower’s regional feature weights and score bounds. |
| 18 | Save Meteor Shower winner | `0x448ce0` | Save the three aim coordinates independently of subsequent scans. |
| 18 | Install Meteor Shower lifetime | `0x448d00` | Clear the cast latch and add ten ticks to readiness. |
| 18 | Execute Meteor Shower | `0x448d20` | Wait for readiness and mana, check the current casting position and cast once at the saved cell center. |
| 35 | Prepare Guardian | `0x45e5e0` | Admit the singleton caster and retain regional and owned observations and the opponent context. |
| 35 | Next Guardian candidate | `0x45e700` | Scan regional observations first, resume the placement stand search, and score covered actors and Lorelei overlap. |
| 35 | Save Guardian winner | `0x45ee10` | Save the aim, stand and travel time independently of subsequent probes. |
| 35 | Install Guardian lifetime | `0x45ee30` | Save the caster’s order, start movement and add 30 ticks to the greater of readiness and movement time. |
| 35 | Execute Guardian | `0x45ef20` | Wait at the saved stand, cast once at the terrain-adjusted aim and restore the previous order. |
| 34 | Prepare Totem of Life | `0x45f160` | Admit the singleton caster and retain owned observations and the opponent context. |
| 34 | Next Totem of Life candidate | `0x45f230` | Apply allied Totem spacing, resume the stand search and score overlapping effects and healing demand. |
| 34 | Save Totem of Life winner | `0x45fac0` | Save the aim, stand and travel time independently of subsequent probes. |
| 34 | Install Totem of Life lifetime | `0x45fae0` | Save the caster’s order, start movement and add 30 ticks to the greater of readiness and movement time. |
| 34 | Execute Totem of Life | `0x45fbd0` | Wait at the saved stand, cast once at the terrain-adjusted aim and restore the previous order. |
| 55 | Prepare Totem of Fear | `0x45fe10` | Check wizard readiness and open regional and owned observation cursors. |
| 55 | Next Totem of Fear candidate | `0x45ff50` | Exclude nearby Totems of Fear of either allegiance, resume stand search and score allies and opponents with observation-specific weights. |
| 55 | Save Totem of Fear winner | `0x4605d0` | Save the aim, stand and travel time independently of subsequent probes. |
| 55 | Install Totem of Fear lifetime | `0x4605f0` | Save the caster’s order, start movement and add 50 ticks to the greater of readiness and movement time. |
| 55 | Execute Totem of Fear | `0x4606e0` | Wait at the saved stand, cast once at the terrain-adjusted aim and restore the previous order. |
| 56 | Prepare Lorelei | `0x460920` | Check wizard readiness, open the regional observation cursor and detect follow-up spells. |
| 56 | Next Lorelei candidate | `0x460ad0` | Adjust the observation around a start site, check effect overlap and caster distance, and score placements with an opponent in range. |
| 56 | Save Lorelei winner | `0x4615a0` | Save the aim, stand and travel time independently of subsequent probes. |
| 56 | Install Lorelei lifetime | `0x4615c0` | Save the caster’s order, start movement and add 50 ticks to the greater of readiness and movement time. |
| 56 | Execute Lorelei | `0x4616b0` | Wait at the saved stand, cast once at the terrain-adjusted aim and restore the previous order. |
| 36 | Prepare Fireball | `0x442e90` | Check readiness and cache nearby opponents and score contexts. |
| 36 | Next Fireball candidate | `0x442fb0` | Resume stand search, cap the damage input and weigh the target and its group. Give an affordable wizard target the stock score of one. |
| 36 | Save Fireball winner | `0x443420` | Save the target, stand and travel time for execution. |
| 36 | Install Fireball lifetime | `0x443440` | Save the caster’s order, move to the stand and add estimated flight time to readiness or movement time. |
| 36 | Execute Fireball | `0x4435f0` | Restore the order if the target dies. Otherwise wait at the saved stand, cast once and restore the order. |
| 49 | Prepare Chain Lightning | `0x4518f0` | Check readiness and cache nearby opponents and score contexts. |
| 49 | Next Chain Lightning candidate | `0x451a10` | Resume stand search, project ordered jumps, charge one candidate count and score positive net damage. |
| 49 | Save Chain Lightning winner | `0x452190` | Save the target, stand and travel time for execution. |
| 49 | Install Chain Lightning lifetime | `0x4521b0` | Save the caster’s order, move to the stand and add five ticks per configured jump to readiness or movement time. |
| 49 | Execute Chain Lightning | `0x4522b0` | Check for target death until the cast has issued. Cast once from the saved stand and restore the previous order. |
| 32 | Prepare Pestilence | `0x44d9f0` | Check wizard readiness, regional observations and the owner’s start-site record. |
| 32 | Next Pestilence candidate | `0x44db10` | Check range and nearby Pestilence, resume stand search and score opponents, owned creatures, mana and Cure. |
| 32 | Save Pestilence winner | `0x44e180` | Save the aim, stand and travel time for execution. |
| 32 | Install Pestilence lifetime | `0x44e1a0` | Save the order, move to the stand and add 50 ticks to readiness or movement time. |
| 32 | Execute Pestilence | `0x44e290` | Cast once at the terrain-adjusted saved aim and restore the previous order. |
| 46 | Prepare Judgement | `0x456750` | Check wizard readiness and retain nearby opponents and scoring contexts. |
| 46 | Next Judgement candidate | `0x456870` | Skip wizard targets, resume stand search and score the resistance-weighted health of affected creatures. |
| 46 | Save Judgement winner | `0x456df0` | Save the actor, stand and travel time for execution. |
| 46 | Install Judgement lifetime | `0x456e10` | Save the order, move to the stand and add 30 ticks to readiness or movement time. |
| 46 | Execute Judgement | `0x456f00` | Wait for cast admission at the saved stand, cast once at the actor and restore the previous order. |
| 29 | Prepare Fire | `0x4583b0` | Check wizard readiness and acquire nearby opponents and scoring contexts. |
| 29 | Next Fire candidate | `0x458610` | Check target susceptibility and caster clearance, resume stand search, and ray-test the Fire forecast. Score opposing and allied actors and apply the wizard-affordability shortcut. |
| 29 | Save Fire winner | `0x4592a0` | Save aim, stand and travel time. |
| 29 | Install Fire lifetime | `0x4592c0` | Capture the previous order, move to the stand and add 60 ticks to the greater of readiness or movement. |
| 29 | Execute Fire | `0x4593b0` | Cast once at the terrain-adjusted aim after the readiness, mana and stand checks, then restore the previous order. |
| 31 | Prepare Super Fireball | `0x4595f0` | Admit nearby opponents or opposing effects, retain score contexts and snapshot effect identities. |
| 31 | Next Super Fireball candidate | `0x4597e0` | Visit eligible effects newest-first before actor targets, resume stand search, and score ray damage to actors and effects, including the caster penalty. |
| 31 | Save Super Fireball winner | `0x45a670` | Save aim, stand and travel time. |
| 31 | Install Super Fireball lifetime | `0x45a690` | Capture the previous order, move to the stand and add 60 ticks to the greater of readiness or movement. |
| 31 | Execute Super Fireball | `0x45a780` | Cast once at the terrain-adjusted aim after the readiness, mana and stand checks, then restore the previous order. |
| 33 | Prepare Sloth | `0x45a9c0` | Check wizard readiness and acquire nearby opponents, filtered caster context and nearby allies. |
| 33 | Next Sloth candidate | `0x45ab30` | Check target status and terrain, resume stand search and score affected groups, distance and caster pressure. |
| 33 | Save Sloth winner | `0x45b280` | Save the aim, stand and travel time. |
| 33 | Install Sloth lifetime | `0x45b2a0` | Save the order, move to the stand and add 50 ticks to readiness or movement time. |
| 33 | Execute Sloth | `0x45b390` | Cast once at the terrain-adjusted saved aim and restore the previous order. |
| 40 | Prepare Tornado | `0x45bc90` | Check wizard readiness and acquire nearby opponents, filtered caster context and nearby allies. |
| 40 | Next Tornado candidate | `0x45be00` | Check caster clearance, resume stand search and score opposing and owned actors at the selected height above the aim. |
| 40 | Save Tornado winner | `0x45c730` | Save the aim, stand and travel time. |
| 40 | Install Tornado lifetime | `0x45c750` | Save the order, move to the stand and add 60 ticks to readiness or movement time. |
| 40 | Execute Tornado | `0x45c840` | Cast once at the terrain-adjusted saved aim and restore the previous order. |
| 17 | Prepare Gooey Blob | `0x443800` | Derive the effect radius and acquire regional opponent groups for a ready singleton wizard. |
| 17 | Next Gooey Blob candidate | `0x443900` | Probe from the nearest group member toward the caster, check safety and existing effects, and resume either the approach aim or the group-center aim. |
| 17 | Save Gooey Blob winner | `0x4445a0` | Save aim, stand and travel time. |
| 17 | Install Gooey Blob lifetime | `0x4445c0` | Save the order, move to the stand and add 50 ticks to readiness or movement time. |
| 17 | Execute Gooey Blob | `0x4446b0` | Check the stand first, then attempt one cast at an occupying actor or the ground and restore the previous order. |
| 19 | Prepare Tangle Vine | `0x44e4d0` | Derive the effect radius, check caster pressure and acquire regional opponent groups. |
| 19 | Next Tangle Vine candidate | `0x44e5e0` | Resume the approach and stand searches, apply spacing against existing vines when appropriate, and score the observation group and the owner's context. |
| 19 | Save Tangle Vine winner | `0x44f030` | Save aim, stand and travel time. |
| 19 | Install Tangle Vine lifetime | `0x44f050` | Save the order, move to the stand and add 12 ticks to readiness or movement time. |
| 19 | Execute Tangle Vine | `0x44f140` | Retire under caster pressure or issue one ground cast after readiness, mana and stand checks, then restore the previous order. |
| 25 | Prepare Lure | `0x452aa0` | Check singleton readiness and begin a scan of nearby opposition. |
| 25 | Next Lure candidate | `0x452ba0` | Check the target and hostile sentry sight lines, resume stand search and score with the nearby support list when present. |
| 25 | Save Lure winner | `0x453140` | Save target, stand and travel time. |
| 25 | Install Lure lifetime | `0x453160` | Capture the order, move to the stand and add the target-height estimate and timing margin. |
| 25 | Execute Lure | `0x453290` | Restore the previous order when the target dies or after one successful cast. |
| 57 | Prepare Illusion | `0x4618f0` | Check spare capacity, combine local observations and score the owner population context. |
| 57 | Next Illusion candidate | `0x461c10` | Check target eligibility and wrapped distance, resume stand search and apply the player penalties to the score. |
| 57 | Save Illusion winner | `0x462090` | Save target, stand and travel time. |
| 57 | Install Illusion lifetime | `0x4620b0` | Capture the order, move to the stand and add 30 ticks to the readiness or movement time. |
| 57 | Execute Illusion | `0x4621a0` | Recheck target activity and health, issue one cast and restore the previous order. |
| 16 | Prepare Spying Eye | `0x4534a0` | Check creature capacity, the owned population and sight lines to observed opponents before selecting a column range. |
| 16 | Next Spying Eye candidate | `0x453750` | Scan wrapped columns, check base and upper placements and score the chosen cell. |
| 16 | Save Spying Eye winner | `0x453f00` | Save the aim, cast stand and travel time. |
| 16 | Install Spying Eye lifetime | `0x453f20` | Save the order, move to the stand and add 30 ticks to the readiness or movement time. |
| 16 | Execute Spying Eye | `0x454010` | Check readiness and the saved stand, issue one terrain-adjusted cast and restore the previous order. |
| 26 | Prepare Raise Dead | `0x449020` | Check capacity, gather corpse observations or admit terrain fallback, and score the owner population. |
| 26 | Next Raise Dead candidate | `0x449310` | Resume corpse or terrain stand search and score the prospective creature profile. |
| 26 | Save Raise Dead winner | `0x449c10` | Save the corpse or terrain aim, cast stand and travel time. |
| 26 | Install Raise Dead lifetime | `0x449c30` | Save the order, move to the stand and add 30 ticks to the readiness or movement time. |
| 26 | Execute Raise Dead | `0x449d20` | Recheck the corpse or terrain aim at the saved stand, cast once and restore the previous order. |
| 11 | Prepare regional movement | `0x438b90` | Check task weight, ordinary root, group readiness and commander. Initialize five attempts and the source context. |
| 11 | Next regional movement candidate | `0x438c70` | Draw a region, check friendly sight and competing region claims, resume each group member’s priority-ordered search and score the combined route. |
| 11 | Save regional movement winner | `0x427650` | Save the region, travel destination, danger threshold, duration and feature vector. |
| 11 | Install regional movement lifetime | `0x439b40` | Register the saved feature vector and return the planned duration. |
| 11 | Execute regional movement | `0x439b70` | Debit eight units, stop the group on risk refusal, and issue movement when an eligible member can advance. |
| 28 | Prepare Teleport | `0x451010` | Check the caster’s active movement order, spell wait and destination placement. |
| 28 | Next Teleport candidate | `0x4511a0` | Check motion mode and score danger at each end, group and caster conditions, and wrapped travel distance. |
| 28 | Install Teleport lifetime | `0x451730` | Reset the issued latch and add 25 ticks to the spell wait. |
| 28 | Execute Teleport | `0x451750` | Wait or replenish mana, reread the current move order and cast once at its fine-coordinate destination when movement still qualifies. |
| 37 | Prepare Lightning | `0x444990` | Require nearby hostile actors or effects, initialize the actor iterator and gather the effect pool. |
| 37 | Next Lightning candidate | `0x444b70` | Visit hostile subtype 69 and 70 effects in reverse order, then actors. Apply cast admission, damage gates and feature scoring. |
| 37 | Save Lightning winner | `0x445350` | Snapshot the selected actor or effect. |
| 37 | Install Lightning lifetime | `0x445370` | Reset the issued latch and add ten ticks and the pulse interval times pulse count to the wait. |
| 37 | Execute Lightning | `0x445390` | Check target activity, readiness and mana, then issue one actor or terrain-offset effect cast. |
| 54 | Prepare group Haste | `0x45d980` | Load the source population and opposing context after wizard and readiness admission. |
| 54 | Next group Haste candidate | `0x45db60` | Visit groups in reverse and score ready unhurried members with move orders, range and group features. |
| 54 | Save group Haste winner | `0x45df20` | Rebuild the ordered cast queue from active, living, same-owner unhurried members of the group. |
| 54 | Install group Haste lifetime | `0x45e1e0` | Combine spell wait, target count and propagation or height delay. |
| 54 | Execute group Haste | `0x45e2c0` | Consume the first target, retry a refused cast at the tail and cool down for ten ticks after a successful cast. |
| 58 | Prepare script-requested casting | `0x446820` | Check the global gate, wizard state and absence of another installed script casting task. |
| 58 | Next script-requested cast | `0x4468a0` | Check binding, script condition, placement and spell knowledge, then write the ground or self-target fields and return script priority. |
| 58 | Save script-requested cast winner | `0x446f60` | Copy pending target, aim, stand, travel and request fields into the installed slot. |
| 58 | Install script-requested cast lifetime | `0x446f80` | Save the previous order, move to the stand and combine wait, travel and turning time. |
| 58 | Execute script-requested cast | `0x447070` | At the saved stand, optionally fund mana, cast, mark the request complete and restore the previous order. |

## Service boundaries

Preparation consumes typed root and commander queries, source iterators,
observation pools and feature-context handles. Kind 8 uses the original
cell-distance comparison and sort permutation over supplied geometry; the
source center and cell coordinates come from the World. Kind 15 receives stable
access to the current caster state and calls readiness before applying the
species filter. The caller owns the readiness and population-feature bodies.

Execution uses ordered source traversal, actor and effect lookups, risk and
busy queries, distance geometry, stand adjustment and command delivery as
services. Kind 8 retains the priority, strict observation distance cutoff,
formation weighting, command ordering and first-placement flag. The portable
implementation uses local scratch records keyed by actor ID and delegates
actor and memory mutation to those services.

Each regional candidate scan retains its target, expansion state and remaining
probe grant across slices. The caller supplies actor and effect stores, spell
readiness, regional queries and metric collection, and the shared feature and
model services. Kind 13 and kind 9 share the recovered installed execution
flow. Kind 15 delegates temporary creature profiles, scorer endpoints, order
storage, target memory, placement and cast delivery to typed services.

Kind 12 owns the ordered retreat walk, its three saved link indices, the
destination ranking and per-member route grants. The caller supplies current
region records and the movement query, obstruction, risk and model services.
Kind 14 delegates observation refresh and command delivery to the World while
keeping the competing-claim, formation weights and stop/queued-move decisions
in portable C++. The general-queue caller owns the installed flag. Kinds 12
and 14 use the original vtables at `0x5c5a14` and `0x5c5a4c`.
[Prior PE32 block comparisons](general-queue-candidates-pe32.md)

Kind 5 keeps the saved actor source distinct from the current group. Lifetime
and installed execution check the saved source. Periodic follower orders
visit the current task group. The portable methods own actor and interaction
matching, count-budget accounting, countdowns, repeat and item control, and
command selection. The World supplies script matching, target and route
lookups, and command and effect endpoints.

The general queue owns evaluator order, candidate continuation, task
registration, source backlinks and cleanup of explicit queue membership.
The caller supplies actor membership, snapshot exchange, lifetime and
factory services. A factory refusal leaves the installed record and its
backlink available to the caller. The portable selector reports that
outcome before performing the cleanup that depends on a fresh evaluator.
[Prior PE32 general queue comparison](general-queue-evaluator-pe32.md)

The first four native fixtures cover 307 checks. The continuation fixture uses the count
selector and portable regional search to yield midway through a kind 13 probe,
save the first winning effect, evaluate a later losing candidate, register the
winner and issue its orders. It also covers the item and cell candidate gates,
spell and observation ordering, all three feature lifetimes, and the summon
score, saved winner, lifetime and cast branches. The isolated i386 fixture
executes six winner copies and five lifetimes, with a recorder in place of
feature registration. The original CRT and portable orderings agree across
512 inputs, including tied sort keys and both size ranges. The retreat and
guard fixture adds 69 checks for threshold and assignment gates, separate
retreat link and member-probe yields, model suffixes, saved winners, risk
rejection, guard formation and the queued move cutoff.

The interaction fixture adds 63 checks. It composes the native general
queue with a kind 5 candidate through a count yield, registration, delayed
movement, item use and completion. It also covers kind 14 cleanup and
factory refusal. The isolated original exercises six interaction methods
with supplied source, movement and order endpoints. The initial fixture
refused a source receiver that exposed the distinction between the saved
actor source and the planning group. [Initial comparison](portable-campaign-interaction-check-20261201.json)

The Cure and Magic Sphere fixtures cover 96 native checks through preparation,
candidate continuation, winner capture, lifetime setup and the existing portable
cast methods. The isolated original fixture exercises all ten entry bodies with
114 assertions over allocation, preparation, candidate refusal and continuation,
winner copy, and lifetime branches. It supplies the original World endpoints
and uses the exact No-CD method bytes. Positive candidate scoring and Sphere
trajectory composition are covered by the native fixtures. Live World service
bindings, full original scoring comparison, and the Sphere target descriptor
flag's producer remain pending. Cure lifetime mode 0 and mode 3 have defined
inputs. Other values read indeterminate scratch in the original and the native
API rejects them. [Wizard evaluator scope](wizard-ai.md#portable-cure-and-magic-sphere-evaluators)

Spells 78 and 84 share singleton ally preparation and the height estimate with
Cure. The 78-check status fixture exercises both scan and cast handoff paths.
The isolated comparison enters all ten original methods and passes 190
assertions, including the order and weights of successful target and area
score inputs. Lookup, geometry and score combination use controlled lower
services. The two early runs caught the spell 84 weight and the area-list
receiver. [Weight diagnostic](portable-campaign-status-feature-diagnostic-20261202.json)
[Count receiver diagnostic](portable-campaign-status-context-diagnostic-20261202.json)

The ally effect fixture adds 94 native checks through both cast handoffs.
It tests spell 74's continued scan after an area refusal and spell 85's
effect reread, score seed and area fallback. The isolated original runs
all ten entries with 217 assertions, covering both weighted scoring paths
and the spell 74 propagation and height branches. List construction,
positioning, regional metrics and score combination use supplied endpoints.
[Ally effect scope](wizard-ai.md#portable-ally-effect-evaluators)

The new fixture adds 225 native checks. The isolated No-CD fixture adds
285 assertions across ten entry bodies. It checks spell 79 collateral
and the score inputs for both spells with controlled World and scoring
services. [Spell 79 and 42 evaluator scope](wizard-ai.md#portable-lucifers-farewell-and-blood-lust-evaluators)

The Excalibur and Haste fixture adds 233 native checks. The isolated
No-CD comparison adds 229 assertions and reaches all ten original
methods, including Haste self-cast from a refreshed order.
[Excalibur and Haste evaluator scope](wizard-ai.md#portable-excalibur-and-haste-evaluators)

The mana fixture adds 267 native checks. The isolated comparison adds
337 assertions, reaches all ten original bodies and verifies the
Unsummon cast descriptor and the full 42-slot reserve scan.
[Mana planner scope](wizard-ai.md#portable-mana-planning)

The area spell fixture adds 318 native checks and 295 isolated original
assertions across all ten entry bodies. It covers stand search resumption,
budget debits, feature ordering, lifetime calculation, and cast and order
handoffs with supplied World and scoring endpoints.
[Magic Mist and Terror scope](wizard-ai.md#portable-magic-mist-and-terror-evaluators)

The Earthbind and Levitate fixture adds 427 native checks and 337 original
assertions. It reaches all ten entry bodies and checks target filtering,
resumed searches, fall damage inputs, lifetime, and cast and order handoff.
[Earthbind and Levitate scope](wizard-ai.md#portable-earthbind-and-levitate-evaluators)

The Gorgon Stare and Subversion fixture adds 532 native checks and
461 isolated original assertions. It exercises all ten bodies and
checks resumption, weighted score arguments, movement, lifetime and the
cast and order handoff. [Scope](wizard-ai.md#portable-gorgon-stare-and-subversion-evaluators)

The Bury and Disenchant fixture adds 489 native checks. It covers the
resumable casting-position search, the unaffected count budget, ordered
impact prediction, both score contexts and the one-shot cast handoff.
[Area impact and original comparison scope](wizard-ai.md#portable-bury-and-disenchant-evaluators)

The Storm Lightning and Meteor Shower fixture adds 401 native checks and
380 isolated original assertions across all ten entry bodies. It covers
effect priority, regional continuation, candidate-budget charges, score
weights and the one-shot cast from the current position.
[Bombardment planner scope](wizard-ai.md#portable-storm-lightning-and-meteor-shower-evaluators)

The Guardian and Totem of Life fixture adds 321 native checks and
328 isolated original assertions across all ten entry bodies. It covers
observation ordering, allied placement exclusion, stand-search resumption,
weighted score inputs, movement, and cast and order restoration.
[Guardian and Totem of Life scope](wizard-ai.md#portable-guardian-and-totem-of-life-evaluators)

The Totem of Fear and Lorelei fixture adds 315 native checks and 330
isolated original assertions across all ten entry bodies. It covers
observation continuation, start-site adjustment, opposing Guardian
exclusion, score inputs, movement and cast ownership.
[Totem of Fear and Lorelei scope](wizard-ai.md#portable-totem-of-fear-and-lorelei-evaluators)

The Fireball and Chain Lightning fixture adds 421 native checks and 450
isolated original assertions across all ten entry bodies. It covers target and group weights,
wizard affordability, ordered jumps through allies, defended targets and
nonpositive predictions, movement, and one-shot cast and order restoration.
[Fireball and Chain Lightning scope](wizard-ai.md#portable-fireball-and-chain-lightning-evaluators)

The Pestilence and Judgement fixture adds 310 native checks and 335
isolated original assertions. It covers regional and actor target
admission, caster clearance, Pestilence spacing, resistance-weighted
impact, score terms, movement and the one-shot cast handoff.
[Pestilence and Judgement scope](wizard-ai.md#portable-pestilence-and-judgement-evaluators)

Campaign World service bindings, timed budgeting and whole-method original
comparisons for the remaining routines are pending. Portable floating-point
operations have focused checks; broad original x87 parity remains open.
See the existing [kind 13 candidate](kind13-candidate-pe32.md),
[kind 13 execution](group-task-execution-pe32.md),
[kind 8 and 9 candidates](wizard-probed-candidates-pe32.md), and
[kind 15 candidate](summon-candidate-pe32.md) scopes.

Run the release fixture separately against the pinned original. Use the main
checkout for immutable inputs and fresh output and report paths.

```sh
python3 -B tools/test-owner-campaign-tasks.py --original-root /path/to/main-checkout \
  --output working/campaign-task-comparison \
  --report research/runtime/campaign-task-comparison-local.json
```

```sh
cmake -S reconstruction/creature-ai -B working/campaign-task-build
cmake --build working/campaign-task-build --target owner-campaign-tasks-test \
  owner-campaign-candidates-test owner-campaign-defence-test owner-campaign-interaction-test \
  owner-campaign-wizard-test owner-campaign-status-test owner-campaign-effects-test \
  owner-campaign-enchant-test owner-campaign-movement-test owner-campaign-mana-test \
  owner-campaign-area-test owner-campaign-elevation-test owner-campaign-control-spells-test \
  owner-campaign-terrain-spells-test owner-campaign-bombardment-test \
  owner-campaign-summon-effects-test owner-campaign-totem-lorelei-test owner-campaign-bolts-test \
  owner-campaign-area-damage-test
ctest --test-dir working/campaign-task-build --output-on-failure
```

```sh
python3 -B tools/test-owner-campaign-wizard.py --original-root /path/to/main-checkout \
  --output working/campaign-wizard-comparison \
  --report research/runtime/campaign-wizard-comparison-local.json
```

```sh
python3 -B tools/test-owner-campaign-wizard.py --status --original-root /path/to/main-checkout \
  --output working/campaign-status-comparison \
  --report research/runtime/campaign-status-comparison-local.json
```

```sh
python3 -B tools/test-owner-campaign-wizard.py --effects --original-root /path/to/main-checkout \
  --output working/campaign-effects-comparison \
  --report research/runtime/campaign-effects-comparison-local.json
```

```sh
python3 -B tools/test-owner-campaign-wizard.py --enchant --original-root /path/to/main-checkout \
  --output working/campaign-enchant-comparison \
  --report research/runtime/campaign-enchant-comparison-local.json
```

```sh
python3 -B tools/test-owner-campaign-wizard.py --movement --original-root /path/to/main-checkout \
  --output working/campaign-movement-comparison \
  --report research/runtime/campaign-movement-comparison-local.json
```

```sh
python3 -B tools/test-owner-campaign-wizard.py --mana --original-root /path/to/main-checkout \
  --output working/campaign-mana-comparison \
  --report research/runtime/campaign-mana-comparison-local.json
```

```sh
python3 -B tools/test-owner-campaign-wizard.py --area --original-root /path/to/main-checkout \
  --output working/campaign-area-comparison \
  --report research/runtime/campaign-area-comparison-local.json
```

```sh
python3 -B tools/test-owner-campaign-wizard.py --elevation --original-root /path/to/main-checkout \
  --output working/campaign-elevation-comparison \
  --report research/runtime/campaign-elevation-comparison-local.json
```

```sh
python3 -B tools/test-owner-campaign-wizard.py --control-spells --original-root /path/to/main-checkout \
  --output working/campaign-control-spells-comparison \
  --report research/runtime/campaign-control-spells-comparison-local.json
```

```sh
python3 -B tools/test-owner-campaign-wizard.py --terrain-spells --original-root /path/to/main-checkout \
  --output working/campaign-terrain-spells-comparison \
  --report research/runtime/campaign-terrain-spells-comparison-local.json
```

```sh
python3 -B tools/test-owner-campaign-wizard.py --bombardment --original-root /path/to/main-checkout \
  --output working/campaign-bombardment-comparison \
  --report research/runtime/campaign-bombardment-comparison-local.json
```

```sh
python3 -B tools/test-owner-campaign-wizard.py --summon-effects --original-root /path/to/main-checkout \
  --output working/campaign-summon-effects-comparison \
  --report research/runtime/campaign-summon-effects-comparison-local.json
```

```sh
python3 -B tools/test-owner-campaign-wizard.py --totem-lorelei --original-root /path/to/main-checkout \
  --output working/campaign-totem-lorelei-comparison \
  --report research/runtime/campaign-totem-lorelei-comparison-local.json
```

```sh
python3 -B tools/test-owner-campaign-wizard.py --bolts --original-root /path/to/main-checkout \
  --output working/campaign-bolts-comparison \
  --report research/runtime/campaign-bolts-comparison-local.json
```

```sh
python3 -B tools/test-owner-campaign-wizard.py --area-damage --original-root /path/to/main-checkout \
  --output working/campaign-area-damage-comparison \
  --report research/runtime/campaign-area-damage-comparison-local.json
```


```sh
python3 -B tools/test-owner-campaign-wizard.py --fire-spells --original-root /path/to/main-checkout \
  --output working/campaign-fire-spells-comparison \
  --report research/runtime/campaign-fire-spells-comparison-local.json
```


```sh
python3 -B tools/test-owner-campaign-wizard.py --ground-effects --original-root /path/to/main-checkout \
  --output working/campaign-ground-effects-comparison \
  --report research/runtime/campaign-ground-effects-comparison-local.json
```


```sh
python3 -B tools/test-owner-campaign-wizard.py --entangling --original-root /path/to/main-checkout \
  --output working/campaign-entangling-comparison \
  --report research/runtime/campaign-entangling-comparison-local.json
```

The Lure and Illusion comparison uses the same pinned executable and isolated
World fixtures.

```sh
python3 -B tools/test-owner-campaign-wizard.py --actor-utility --original-root /path/to/main-checkout \
  --output working/campaign-utility-comparison \
  --report research/runtime/campaign-utility-comparison-local.json
```

The Spying Eye and Raise Dead comparison uses the pinned No-CD executable
and isolated World fixtures.

```sh
python3 -B tools/test-owner-campaign-wizard.py --scout-raise --original-root /path/to/main-checkout \
  --output working/campaign-summoning-comparison \
  --report research/runtime/campaign-summoning-comparison-local.json
```


The final comparison exercises selected paths in each of the 24 entries
and checks the original five vtables. Kind 28 uses the shared return-only
save slot. World observations, lower edge expansion and effect dispatch
remain caller services.

```sh
python3 -B tools/test-owner-campaign-wizard.py --final --original-root /path/to/main-checkout \
  --output working/campaign-final-comparison \
  --report research/runtime/campaign-final-comparison-local.json
```
