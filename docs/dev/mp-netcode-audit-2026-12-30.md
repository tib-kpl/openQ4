# Online play audit, 30 December 2026

A review of online play on `main` at 5bd78c6d3 (network protocol 2.44): the
channel, snapshots, client timing, prediction, remote players, lag compensation,
hit registration, projectiles, what a client is told, and what a player can see
of their connection. It records what was found, what openQ4 should aim for and
in which order. No engine or game code was changed. The work is MP-27 to MP-38
in the [roadmap](roadmap/multiplayer.md); this document holds the evidence.

## In short

- **Six defects need no new network format** and come first (MP-27). The worst
  one shakes the view for half a second after every correction when the game
  runs above 60 fps. It is in 0.15.0 and 0.16.0.
- **The base is sound.** Commands are predicted, the shooter's hit-scan shots
  are drawn on the frame that fires them, and the server can rewind players.
  Earlier rounds closed the serious channel and flood defects.
- **What is missing is what shooters have added since Quake 4:** loss and delay
  known for every packet, remote players drawn at a time both ends know exactly,
  snapshots cut to fit the link, and the shooter's own rockets drawn at once.
- **Changes to the packets should share one new protocol** (MP-29). Protocol 2.45
  is taken by the multiplayer half of the speed correction
  ([#315](https://github.com/openQ4/openQ4/issues/315)), so they take the one
  after it.
- **The largest step needs the project owner's decision:** drawing remote
  players from a short buffer changes what is on screen and how shots are judged
  (MP-31). See [decisions](#decisions-for-the-project-owner).

## How it was done

- The code was read from the socket to the drawn frame. What the rounds of
  24 October to 17 November fixed was left out. What they left open is named as
  already known.
- The two correction defects were run, not only read: the production function
  `idPlayer::PredictionErrorDecay` was compiled into a small harness that
  follows the client's frame loop. Horde's easing was modelled, and packet sizes
  were counted from the writer. See [models and sizes](#models-and-sizes).
- Eleven existing network fixtures were run on this tree and pass
  ([checked](#checked)).
- **No match was played and no traffic was captured.** Every figure called
  measured comes from the
  [network qualification record](mp-network-qualification.md). The other three
  defects and all the limits are read from the code. Each defect needs its
  failing case run before it is fixed.
- Where openQ4 should aim was compared with
  [published designs](#reference-designs).

## Confirmed defects

All six are in MP-27. None needs a new network format.

| Defect | Where | What the player sees | Failing case |
|---|---|---|---|
| **A correction throws the view back above 60 fps.** A snapshot read between ticks is replayed up to the frame already on screen, and that frame is drawn. The decay factor there is exactly 1, the test asks for less than 1, and the corrected place is drawn unsmoothed. The next tick puts 86% of the error back. In 0.15.0 and 0.16.0. | `idPlayer::PredictionErrorDecay` (`Player.cpp:19955`), the replay after the tick loop in `idAsyncClient::RunFrame` (`AsyncClient.cpp:3813`) | The view shakes after knockback, a jump pad or anything else the client did not predict: about 6 throws a correction at 144 fps and 7 at 240, each up to 86% of the error. Almost none at 60 fps. | The harness below; in play, take knockback at 144 fps with 50 ms of `net_forceLatency`. |
| **A correction does not end on time.** Each snapshot measures what is left of the error and starts a new 112 ms decay on it. | The same function; `UpdatePresentationViewState` (`Player.cpp:17952`) turns camera interpolation off until it ends | An 8-unit correction lasts about 640 ms. Until then the camera moves in whole ticks, whatever the display's refresh rate. | The same harness, at any frame rate. |
| **Horde monsters move at the snapshot rate.** A monster closes its gap to the last snapshot on every replayed tick instead of once a frame, so it nearly arrives and then waits. In 0.16.0. | `idAI::ClientPredictionThink` (`AI_Network.cpp:964`) | Monsters advance in steps about 30 times a second, and worse with ping. | A monster walking at a constant speed: the spread of its drawn steps grows with `net_forceLatency`. |
| **A round trip of 500 ms or more is never measured.** The server remembers only its newest ping and sends one every half second, so a later reply never matches. | `SendPingToClient` (`AsyncServer.cpp:2208`), the reply at 2606 | The scoreboard shows 0, or the last value from before the link got slow. With lag compensation on, nothing is rewound for that player. | `net_forceLatency 260` on both ends. |
| **Splitscreen guests have no ping and no rewind.** The ping and the prediction lead are kept only for the player who owns the connection. | `AsyncServer.cpp:2615` and `:2701`; read per slot by the scoreboard and `EstimateMPLagCompensation` | Guests always show 0. With lag compensation on, player one's shots are rewound and the guests' are not. | A remote two-seat client; compare both rows of `lagCompStatus`. |
| **A press shorter than one command is lost.** Every waiting input event is read before a command is built, and the command asks only what is held at that moment. A press and its release in one batch leave nothing. | `GetDirectUsercmd`, `SetButtonAction` and `CmdButtons` (`UsercmdGen.cpp:2635`, `:1991`, `:1550`) | A quick click or tap during a long frame does nothing. Jump, attack or zoom bound to the mouse wheel never works, in the campaign and in multiplayer. Weapon selection is safe: it travels as an impulse. | Bind `MWHEELUP` to `_moveup` and turn the wheel. |

## Limits

These work as written. Each keeps online play short of what current shooters do.

### Packets and the channel

| Limit | Where | Work |
|---|---|---|
| A packet carries no acknowledgement of the packets received, so neither end knows the delay, jitter or loss of its link. The only delay is one raw ping sample every half second, which includes a client frame. That sample also caps the rewind, so a low one under jitter cuts it short. | `MsgChannel.cpp`; `AsyncServer.cpp:2606` | MP-28, MP-29 |
| Every reliable message still waiting is sent again in every packet until it is acknowledged, in both directions. | `idMsgChannel::WriteMessageData` (`MsgChannel.cpp:323`) | MP-29 |
| A snapshot larger than one packet is lost whole when any piece is lost: at 5% loss, three pieces lose 14% of such snapshots. | `MsgChannel.cpp` fragment assembly | MP-29 |
| The snapshot base moves by a reliable message for every snapshot acknowledged (already a decision under MP-08), and a client that cannot apply one ends the session with an error. | `AsyncServer.cpp:2107`, `AsyncClient.cpp:2323` | MP-29 |
| The coding removes runs of zeros and nothing else. A changed coordinate costs 33 bits however little it moved. | `BitMsg.cpp:704`; `idAI::WriteToSnapshot`; `idPhysics_Player::WriteToSnapshot` | MP-29 |
| **39% of an aiming player's command data is never used.** The raw mouse counters are read by one function that never runs, and the server overwrites the game time. Snapshots repeat both to the other players. | `WriteUserCmdDelta` (`AsyncNetwork.cpp:368`); `RouteGuiMouse` (`Player.cpp:13937`), reached only if `ActiveGui()` is not `focusUI`, which is what it returns | MP-29 |

### Snapshots

| Limit | Where | Work |
|---|---|---|
| Snapshots go out every second frame, about 30 a second. A remote player's newest known place is on average half an interval older than it needs to be. | `net_serverSnapshotDelay` 33 | MP-30 |
| A snapshot has no budget and no order of importance. If it overflows or the rate refuses it, all of it is dropped, with the tracers, impacts and effects queued beside it. | `SendSnapshotToClient` (`AsyncServer.cpp:2273`), `idGameLocal::WriteSnapshot` (`Game_network.cpp:988`) | MP-30 |
| The rate is a fixed ceiling. The server does not slow down on a link that is filling up (measured on 24 October: 1.7 times the demand on a 6 KB/s link; already a decision under MP-08). | `idMsgChannel` rate bucket | MP-30 |
| `net_clientMaxRate` is sent once, in the connect request, so a change waits for the next join. The guides say so; the settings page offers it at any time. | `AsyncClient.cpp:3479` | MP-30 |
| Each recipient's snapshot is written from scratch, one after another, on the main thread. | `idGameLocal::WriteSnapshot` | MP-30 |
| What a client may see is worked out from where the server has its player, not from where that player will be when the snapshot is drawn. With ping, an opponent can appear late at a corner. | `Game_network.cpp:1029`, `:1275` | MP-30 |
| Reload, powerup, teleport and other entity events are reliable and go to every client, near or far; some only to the same Tourney arena. | `idEntity::ServerSendEvent` and `ServerSendInstanceEvent` (`Entity.cpp:6846`, `:6887`) | MP-30 |

### Client timing and input

| Limit | Where | Work |
|---|---|---|
| The lead follows a change in delay by 1 ms a snapshot, about 30 ms a second, so a round trip that grows by 100 ms takes about three seconds to follow, with late commands until then. Protocol 2.45 makes the steering exact but keeps this pace. | `AsyncClient.cpp:1969` | MP-28 |
| The lead's safety margin does not know the link's jitter. | `PredictionMargin.h` | MP-28 |
| Five older commands are repeated in every packet whatever the loss: more than a clean link needs, and less than a burst longer than five frames needs. | `net_clientUsercmdBackup` 5 | MP-28 |
| A press that arrives in a command after its frame has run is never carried out. | `AsyncServer.cpp:2618` | MP-28 |
| A shot uses the aim at the next command, up to 16 ms after the click. In a turn of 360 degrees a second that is up to 5.8 degrees. | `UsercmdGen.cpp:2635` | MP-32 |

### Remote players

| Limit | Where | Work |
|---|---|---|
| A remote player is set back to the snapshot and moved one tick for each new frame. Uneven arrival goes straight into the motion and is blurred by the correction smoothing. There is no buffer to even it out. | `idPlayer::NonLocalClientPredictionThink` (`Player.cpp:19704`) | MP-31 |
| Remote bodies move once a tick on every display (HF-05's decision, because of the rewind). | [presentation owners](presentation-owners.md) | MP-31 |
| The server estimates how old the shooter's picture was from the lead and the ping. The body it tests is the unsmoothed one, not the one drawn. | `EstimateMPLagCompensation` (`Game_local.cpp:12694`) | MP-31 |

### Hit registration

Lag compensation is off by default; these apply with it on.

| Limit | Where | Work |
|---|---|---|
| The rewind takes the newest stored place that is old enough, so it is up to one frame too old: up to 1.6 units for every 100 units a second the target moves. | `SelectMPLagCompensationFrame` (`Game_local.cpp:12605`) | MP-32 |
| The history keeps place and facing but not height, so a player who ducked or stood up in between is tested at the wrong height (already recorded under MP-07). | `CaptureMPLagCompensationFrame` (`Game_local.cpp:12434`) | MP-32 |
| Doors, lifts and other movers stay in the present while players are rewound. | `BeginMPLagCompensation` (`Game_local.cpp:12877`) | MP-32 |
| Every pellet moves every player back and forward again. The lightning gun does so on every frame it fires. | `idGameLocal::HitScan` (`Game_local.cpp:13239`), `WeaponLightningGun.cpp:326` | MP-32 |

### Projectiles

| Limit | Where | Work |
|---|---|---|
| A client never launches its own rocket, nail or grenade; it waits for the server's. With 50 ms each way (a lead of 144 ms) a rocket at 935 units a second first shows about 135 units from the gun. | `rvWeapon::LaunchProjectiles` (`Weapon.cpp:4119`) | MP-33 |
| Projectile spread comes from the server's own random stream, so a client could not predict it. | `Weapon.cpp:4154` | MP-33 |
| Multiplayer rockets start 50 ms ahead of the gun at any ping. | `predictTime` in the projectile's definition; `Projectile.cpp:124` | MP-33 |
| Remote projectiles are drawn in the present and remote players in the past, so an enemy's rocket does not leave the gun that is drawn. | `idProjectile::DeadReckonOrigin` (`Projectile.cpp:417`) | MP-33 with MP-31 |

### Prediction

| Limit | Where | Work |
|---|---|---|
| Jump pads (already a decision under MP-08), teleporters and item pickups wait for the server. | `Player.cpp:19546`; `idItem::Pickup` (`Item.cpp:937`) | MP-34 |
| The local player collides with other players and monsters where they are drawn, not where the server has them, so touching one causes a correction. | the replay's use of remote physics | MP-34 |
| Every snapshot replays every entity in it for every tick of the lead, so the cost grows with ping and with the crowd. Remote players also redo their animation, weapon and effects on each pass (0.3 to 0.5 ms with fifteen players, by the [17 November](mp-audit-2026-11-17.md#per-frame-cost) estimate). | `idGameLocal::ClientPrediction` (`Game_network.cpp:4009`) | MP-34 |

### What a client is told

| Limit | Where | Work |
|---|---|---|
| Every player the server counts as possibly in view is sent with exact health, armour, weapons owned and buying credits. A modified client can show them. | `idPlayer::WriteToSnapshot` (`Player.cpp:20110`) | MP-35 |
| Opponents' commands are passed on up to five frames before they take effect, with their raw mouse counters. | `AsyncServer.cpp:2366` | MP-35 |
| The hit-scan spread can be worked out in advance (already a decision under MP-08). | `idGameLocal::HitscanSpreadSeed` (`Game_local.cpp:13118`) | MP-35 |
| Traffic is not encrypted. The 16-bit packet tag stops outsiders, not someone on the path. | `Net_PacketTag` | MP-35 |

### Seeing and reaching the connection

| Limit | Where | Work |
|---|---|---|
| The lagometer draws the lead and the repeated commands. It shows no ping, jitter, loss, rate, refused snapshots or rewind. | `src/game/Lagometer.cpp` | MP-36 |
| A player behind a router cannot host without forwarding a port, and there is no relay (Steam's is OPT-09). | -- | MP-37 |
| A dead connection is noticed after 40 seconds, and the player has to join again by hand. | `net_clientServerTimeout`, `net_serverClientTimeout` | MP-37 |

## Where openQ4 should aim

**One timeline.** The server owns the clock. A command says which server frame it
is for, which it already does, and also which moment of the other players was on
screen, which it does not. Everything else follows:

1. **Your own player is drawn in the present,** predicted, with every push the
   client can work out for itself. Corrections are rare, end in about a tenth of
   a second and never move backwards.
2. **Other players and monsters are drawn a fixed, short time in the past,**
   between two snapshots that have already arrived. Motion is even at any frame
   rate, and one lost snapshot does not show.
3. **A shot is judged against what was drawn.** The server rewinds to the moment
   the command names, within a limit, instead of estimating it.
4. **Your own projectiles leave the gun when you fire** and join the server's
   copy in flight.
5. **The server sends what matters first,** as often as the link takes it.

The buffer costs delay, and sending more often pays for much of it. To hide one
lost snapshot it has to hold two snapshot intervals and some room for jitter: 64
ms at today's rate, 32 ms with a snapshot every frame. A snapshot every frame is
also 8 ms fresher on average. What remains is the 16 ms frame itself; a faster
simulation is OPT-01, not this work.

### Proposed budgets

Proposed for MP-38, to be confirmed against its first baseline run. "Today" is
recorded or modelled, not newly measured.

| Measure | Today | Budget |
|---|---|---|
| View after a correction | thrown back 6 to 7 times above 60 fps; 640 ms | never thrown back; done in 120 ms |
| Place tested against place drawn, for a moving target | not measured | within 1 unit |
| Commands late after the round trip grows by 100 ms | for about 3 s | for under 0.5 s |
| Late commands on a steady link with 20 ms of jitter | none in the 13 November model | none, without a longer wait |
| Own projectile, 50 ms each way | about 144 ms after the shot | on the frame that fires it |
| Drawn steps of a monster at constant speed | spread 2.6 to 3.1 units for a 3.2-unit step | 0.6 units with MP-27, 0.3 with MP-31 |
| Snapshots lost at 5% packet loss | 5% in one packet, 14% in three | 6% at any size |
| A 6 KB/s link in a three-bot match | snapshots fall 28%, lead 224 ms | no growing queue; nearest players at the full rate |

## Order of work

1. **MP-27, the six defects.** Independent of everything else.
2. **MP-38's closed loop and MP-36's display,** so that later changes are
   measured instead of felt.
3. **Protocol 2.45** lands on its own.
4. **One protocol after it,** with MP-28's acknowledgements, MP-29's coding,
   MP-31's view time and MP-33's shot numbers. Fields a later step needs go in
   now, so the protocol changes once. Older demos keep playing (MP-21, MP-24).
5. **MP-30 and MP-31** behind settings, then the decision on the defaults,
   including lag compensation (MP-07).
6. **MP-32 to MP-35 and MP-37** in any order.

## Decisions for the project owner

| Decision | Choices | Recommendation |
|---|---|---|
| **Remote players from a buffer** (MP-31). HF-05 keeps remote bodies on the tick, and the speed correction left them and the rewind as they are. | Keep it that way; or build the buffer behind a setting and compare. | Build and compare. Change the default only if the drawn and the tested place agree within budget and people prefer it in play. |
| **Lag compensation on by default** (MP-07), and its limit, now 200 ms. | Off; on. | On, once MP-31 and MP-32 meet their budgets. Until then a shot is judged by an estimate. |
| **The scope of the next protocol** (MP-29). | One change that holds every field; or several. | One. Each protocol splits the players between versions. |
| **What opponents' data to hold back** (MP-35). | Health, armour, weapons owned and credits; also inputs. | Hold back the first four. Team mates, spectators and demos keep them. |
| **Encryption and a relay** (MP-35, MP-37). | Neither; encryption; both. | Encryption when a library is chosen. A relay costs money to run and waits for OPT-09. |
| **Whether MP-27 joins the 1.0 gate.** It is listed after 1.0, as new tasks are. | Leave it there; move it into the gate. | Move it. The defects are in features that are on by default. |

## Models and sizes

### Corrections

The production `PredictionErrorDecay` ran in a loop that follows
`idAsyncClient::RunFrame`: ticks at 62.5 a second, a snapshot every second tick
with up to 6 ms of random delay, a lead of nine ticks, one 8-unit correction and
exact prediction after it. Each row is the mean of 2,000 runs.

| Rule | Frame rate | Snapshots read between ticks | View thrown back | Camera on whole ticks |
|---|---:|---:|---:|---:|
| As shipped | 60 | 1% | 0.2 times | 649 ms |
| As shipped | 144 | 57% | 5.8 times | 640 ms |
| As shipped | 240 | 74% | 7.4 times | 640 ms |
| The replayed frame keeps the whole error | 144 | 57% | 0 | 640 ms |
| The same, and a running decay is left to finish | 144 | 57% | 0 | 102 ms |

One run at 144 fps with every snapshot between two ticks drew these offsets, in
units: 8.0, 0, 0, 6.9, 6.9, 5.7, 0, 4.9, 4.9, 4.9, 4.1, 0.

The last two rows are candidate rules tried in the harness only. `CalculateRenderView`
runs on every replayed pass, so the place does reach the screen. What the
first-person weapon does on those frames was not checked. The harness is
`.tmp/netcode-audit/correction_smoothing.py`, outside the repository; MP-27's
fixture should replace it.

### Horde monsters

A monster at 200 units a second should move 3.20 units a frame. The easing loop,
modelled with a snapshot every second tick:

| Lead | As shipped: steps, spread | Once a frame: steps, spread | Behind the present, shipped and once a frame |
|---|---|---|---|
| 3 ticks (LAN) | 0.61 to 5.79, 2.59 | 2.69 to 3.71, 0.51 | 82 ms, 114 ms |
| 6 ticks | 0.20 to 6.20, 3.00 | 2.69 to 3.71, 0.51 | 123 ms, 162 ms |
| 9 ticks (50 ms each way) | 0.07 to 6.33, 3.13 | 2.69 to 3.71, 0.51 | 169 ms, 210 ms |

Easing once a frame draws the monster 32 to 41 ms later. The server's monster
rewind has to include that, or shots at the drawn monster miss. MP-31's buffer
replaces the easing.

### A command packet

Counted from `WriteUserCmdDelta` and the packet header, for a packet of six
commands (the newest and five repeats) before the channel's own header and
packing. "Aiming" moves the view up, down and sideways in every command.

| Player | Whole packet | Raw mouse counters | Game time | Never used |
|---|---:|---:|---:|---:|
| Aiming | 91.5 bytes | 25.2 | 10.9 | 39% |
| Idle | 51.5 bytes | 5.2 | 10.9 | 31% |

## Reference designs

Read for this audit:

- Riot Games, [Peeking into VALORANT's netcode](https://www.riotgames.com/en/news/peeking-valorants-netcode):
  the client tells the server which moment it was looking at when it fired, and
  the server rewinds to it within a cap set per region. The server aims for half
  a frame of buffered movement, the client for one.
- Glenn Fiedler, [State synchronization](https://gafferongames.com/post/state_synchronization/):
  each object gathers priority until it is sent, so what did not fit goes first
  next time. Large corrections are smoothed quickly and small ones slowly.
- Glenn Fiedler, [Snapshot compression](https://gafferongames.com/post/snapshot_compression/):
  rounded positions, and differences against a snapshot the other end is known
  to have.

Known designs whose pages were not opened here:

- Valve, [Source multiplayer networking](https://developer.valvesoftware.com/wiki/Source_Multiplayer_Networking)
  and [Lag compensation](https://developer.valvesoftware.com/wiki/Lag_Compensation):
  an interpolation delay that covers one lost snapshot and is part of the rewind.
- Blizzard, [Overwatch gameplay architecture and netcode](https://gdcvault.com/play/1024001):
  the client sends more input when packets are lost.
- [RFC 9002](https://www.rfc-editor.org/rfc/rfc9002.txt), section 5: estimating
  the least, smoothed and varying round trip from acknowledgements.

## Checked

On this tree, natively compiled where the fixture has code to run; all pass:
`mp_client_prediction_state.py`, `mp_lag_compensation_state.py`,
`mp_predicted_hitscan_state.py`, `network_security.py`,
`network_channel_backlog_state.py`, `network_fragment_state.py`,
`network_impairment_state.py`, `network_impairment_contract.py`,
`async_client_frame_contract.py`, `async_usercmd_window_contract.py` and
`oob_reply_budget_state.py`. None of them covers the six defects.

## Not covered

- A real match, a real link, another machine or another architecture. The real
  WAN and architecture gates keep their 28 October deferral.
- How large and how frequent corrections are in play. The harness starts from an
  8-unit one.
- Server cost: no frame time was measured, so MP-30 and MP-34 begin with a
  baseline.
- Voice traffic (AUD-05), demo formats beyond their compatibility (MP-21 to
  MP-24), bots and movement parity (MP-20).
