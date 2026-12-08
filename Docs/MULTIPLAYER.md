# MX Apex multiplayer plan

Johnny, 2026-11-11: "yes it needs to be multiplayer ... multiplayer is essential". This is the plan. No netcode is written yet. PHYSICS
leads (sections 1-6: the bike, contacts, AI, ground, fairness); PRODUCTION owns sections 7-9 (sessions and hosting, per-player
saves, the private home). The stages are in section 10.

## 0. Ground rules (for all new code, from now)

- The bike sim stays **local to its rider**. Nobody else steps your bike; everyone else sees snapshots of it.
- Money, ownership, inventory, race state, entry lists, schedules and the world clock are **server-authoritative**, keyed by
  player id. No "the one player" singletons; no `GetPlayerPawn(0)` / `GetPlayerController(0)` in new gameplay code (9 such
  calls exist today in Source/MyProject4; each gets a ticket in stage 0).
- Anything only one player can see (roost, dust, skid-mark looks, sounds, camera) stays local and is never replicated.

## 1. How the bike replicates

**The model: owner-simulated, server-relayed** (what MX Bikes and most bike / kart games do). Lockstep is out: the sim runs at
2000 Hz with floating-point state and per-rider settings, so two machines would drift apart in a fraction of a second.

- **Your machine** runs your bike's 2000 Hz `mxb::BikeSim` exactly as now (`UMXBikeV2Component`, game thread). Input never leaves
  your machine; only the result does.
- **Snapshot**, sent to the server unreliably at **30 Hz** (60 Hz in a race), about 100 bytes:
  - server-clock time stamp;
  - chassis position (mm precision in a quantised local frame), orientation (smallest-three quaternion), linear and angular velocity;
  - steering angle, fork and shock travel, both wheel spins;
  - rpm, gear, throttle, clutch;
  - rider body offset and stance (for RIDER RIG's pose);
  - per wheel: in contact, load, slip power, slip speed (remote roost, ruts and skid marks);
  - flags: crashed, rider ejected, respawned this frame (a teleport: no interpolation across it).
- The **server** keeps the last snapshot of every rider, checks it (section 6), and forwards it to the other clients at the same
  rate. Relevance: riders over 600 m away are sent at 5 Hz; riders in another private instance (section 9) are not sent at all.
- **Remote bikes are kinematic proxies, not sims**: an actor with the bike mesh, the rider rig and a contact shape, posed from
  snapshots. Nothing steps them.
  - Interpolation buffer: render remote bikes **100 ms in the past** (3 snapshots at 30 Hz), Hermite on position and velocity,
    slerp on rotation.
  - When packets stall: extrapolate for up to **250 ms** with the last velocity, ballistic (gravity only) when both wheels were
    off the ground, so a remote bike in the air follows its arc. After that it freezes and fades to a ghost until snapshots return.
  - Forks, shock, wheels, bars and the rider pose come from the snapshot values; no suspension maths on the proxy.
- **Bandwidth**: 8 riders x 30 Hz x ~100 B is about 24 KB/s down per client; 16 riders in a race at 60 Hz is about 96 KB/s.
  Both are fine on home broadband.

## 2. Bike-to-bike contact

Each rider's own sim decides what happens to their own bike; that is the only way contact can feel immediate at 2000 Hz.

- A remote proxy carries a collision shape on WorldDynamic, tagged `MXDynamicGround` and `MXMass:<bike + rider kg>`. That is the
  same contract WORLD LIFE's cars and people use (11-10 / 11-11 rounds). The local sim already handles such bodies: faces
  (`wallStop`), mass-shared impulses (`wallMassShare`), body edges (`wallEdge`), the person crash rule (`bodyCrashV`).
- The proxy's velocity comes from the snapshot, so the mass-shared impulse uses the true closing speed.
- **Each side applies its own share.** When my sim detects a hit on your proxy, I apply my share at once and send the server a
  contact event (point, normal, impulse, time). The server forwards it to you; your sim applies the opposite share as an external
  impulse (`Sim->ext`, the same path the skitch tow uses) if your own sim has not already registered that contact within 150 ms.
  So a hit is felt on both bikes even when one side's view was a few metres stale.
- Rider crashes stay local: your crash detector decides your crash.
- Per-race ruleset option "ghost riders" (no contact) for time trials and for laggy lobbies.
- **Turning contact off** for a proxy (ghost riders, or the 3 s after a private-zone exit in section 9) means two things on the
  local machine: its collision shape stops blocking the WorldStatic channel (the bike's ground trace and faces never see it), and
  the server drops contact events involving it. Nothing changes inside the sim.

## 3. AI racers, traffic, people, props

| What | Who simulates | What others get |
|---|---|---|
| AI racers (VEHICLES' `AMXAIRider`: their own `mxb::BikeSim`) | the server, at 1000-2000 Hz, inside race venues only | the same snapshots as a player bike |
| Traffic, civilians, police (WORLD LIFE) | the server | transforms at 10-20 Hz, interpolated; ragdolls are local cosmetic after the hit |
| Track props (cones, tape, r128) | the server, low rate | their state when hit (moved / fallen) |
| Rocks thrown, items picked up | the server | spawn / despawn events |

- AI racers need a ground on the server. Venues use heightfields (`FMXHeightmapTerrain`), which need no rendering. The open world
  uses traced collision, which a server has too. `UMXBikeV2Component::GetGroundFn()` (added 11-11) is the hook.
- A player hitting a car or person: the player's sim reacts locally (as now), and a hit event goes to the server. The server
  applies the ragdoll or knock-back with the mass-shared impulse and replicates the result.

## 4. Ground, ruts, roost

- **Terrain** is identical on every machine (same maps, same venue cfg files). The cooked build must ship the same `Saved/`
  terrain cfgs, surface masks and roost colour maps, or move them to Content (open item for PRODUCTION's packaging).
- **Ruts (deformation layer)** affect handling, so everyone needs nearly the same ruts:
  - every machine digs from **every** bike: its own bike at 2000 Hz as now, remote bikes at the snapshot rate from the replicated
    per-wheel load and slip (`mxb::DigWheels` with the snapshot's wheel state), so ruts converge to within a few mm;
  - a joining player gets the server's layer once: dirty tiles only, 64 x 64 nodes as float16, about 8 KB per tile, compressed;
  - the server also owns "track reset" (MX Bikes' `!track reset`): one event, everyone clears.
- **Roost, dust, skid-mark looks**: local cosmetics driven by the replicated slip power and slip speed. Skid marks themselves live
  in the layer, so they are shared the same way as ruts.

## 5. Settings and the core's statics

The core keeps its tuning in static members (`BikeSim::air*`, `wall*`, `tune*`; 104 of them in MXBSim.h). That is fine on a client,
since only one bike is simulated there. Two places it matters:

- **Server-run AI racers** all share the server's statics: they run the defaults (or a race preset), never a player's.
- **A listen-server host** simulates their own bike with their settings, and the AI with the same statics. Stage 0 moves the
  statics the AI must not inherit into a per-sim settings struct; that is a mechanical change, bit-for-bit checked by the AK
  harness references.

## 6. Fairness and cheating limits

The client is trusted to simulate its own bike, so the server checks what it can, cheaply, on every snapshot:

- **Speed and acceleration**: speed under the bike set's top speed + 15 %; acceleration under 4 g except in the frames around a
  contact or landing.
- **Continuity**: no position jump over 1 m between snapshots unless flagged as a respawn, and respawns only at server-known
  respawn points.
- **On the ground**: a bike claiming contact must be within 0.5 m of the terrain under it.
- **Timing is the server's**: lap and split times come from the server's own gate crossings on the snapshots. Client-reported
  times are ignored. The holeshot and the finish order are decided there too.
- **Race rulesets**: assists that are "external couples, not physics" (landing assist, lean help, whip yaw, air assists) are
  declared per race (allowed / capped / off). Each client reports a hash of its active settings when it joins, and the server
  rejects a mismatch.
- Out of scope for now: memory editing and a modified client. If it ever matters, the server can re-simulate a suspicious lap
  from the inputs (the core is deterministic on one machine).

## 7. Sessions and hosting (PRODUCTION)

**One world, one host.** Everyone is on the same map (MXWorld) with the same venues; the host is the authority for everything in
section 0. Single player becomes *a listen server with one player*, so there is one code path (no "offline mode" branch to rot).

| Stage | Host | Finding a game | Accounts |
|---|---|---|---|
| 1-4 (LAN) | a player's PC (listen server: `open MXWorld?listen`) | UE's `OnlineSubsystemNull` LAN session search; or type an IP | none: a stable local player id (section 8) |
| 5a (internet, friends) | still a player's PC | Epic Online Services (EOS) sessions + its P2P relay, so nobody opens router ports | Epic account (EOS Connect); Steam later if Johnny ships there |
| 5b (hosted) | a dedicated server (no rendering, section 5 / 10) | EOS sessions | as 5a |

- **Engine limit to decide early (Johnny):** a dedicated-server build target needs Unreal built from source (GitHub); the launcher
  engine we use cannot build one. Stages 1-5a need nothing extra. 5b means a source engine (a large one-time setup, kept on the
  same 5.8.4 tag), or a rented "listen server in the cloud" instead.
- **Join flow (GAME menu, new MULTIPLAYER page):** Host (LAN / friends, max players 8 at first, 16 later, password optional),
  Join (the list of found sessions: host name, players, where the host is, ping), Leave. Joining loads MXWorld and spawns you at
  your own home (section 9), so a join never drops you into someone's race.
- **Venue streaming with several players:** today PRODUCTION's streaming (`UMXProductionSubsystem::TickStreaming`) loads the
  venues near "the player". Multiplayer: the **server** keeps loaded the union of every player's nearby venues (actors in a level
  only replicate while the server has it loaded); each **client** shows only its own nearby set. Same 1.5 / 2.5 km distances.
- **Races from the phone:** the Races app's Join becomes a server request; the server owns the schedule, the entry list, the gate
  and the timing (VEHICLES, section 6). The phone shows the server's list; nothing about a race is decided on a client.
- **Dropped player:** the server keeps the slot 120 s (in a race: DNF after 60 s, the bike removed from the track at once). The
  rider comes back at home with the profile as last saved (section 8). **Host leaves:** everyone's profile is saved first (the host
  sends each client its profile, section 8), then the session ends with a message, not a crash.
- **World clock:** the server's (`AGameStateBase::GetServerWorldTimeSeconds` + a replicated hour offset); `MXClock::Total` reads it
  when a game state exists. Only the server sets the hour.
- **Packaging (open item from section 4):** the runtime files PHYSICS reads from `Saved/` (terrain cfgs, surface masks, roost
  colour maps) move to `<project>/Data/Physics/` (COORD's 16:14 rule: runtime data in Data/), staged in a cooked build with
  `+DirectoriesToAlwaysStageAsNonUFS=(Path="../Data")` in DefaultGame.ini. Every machine then reads the same files.

## 8. Per-player saves (PRODUCTION)

**Player id:** LAN has no accounts, so the first run makes a GUID and keeps it in the local profile; with EOS it becomes the EOS
product user id (the local GUID is linked once, so nothing is lost).

| On the server, per player id (authoritative) | On the player's PC only (never sent) |
|---|---|
| wallet: money, earned total, history (today `UMXProfileSave`) | GAME / graphics / audio settings (`GameUserSettings.ini`) |
| owned property (the mansion), owned bikes + their setups | controls, camera, HUD, phone layout |
| parts and items, and **where** each one is: home / truck id / fitted to bike id | assists the player likes (a race ruleset can override them) |
| garage contents (which owned bike is in which slot) | the Social app's clip files (only their list is shared, when posting goes online) |
| progression: race results, leaderboard entries, odometer | the replay buffer |

- **The profile travels with the player on LAN and in friends' games.** At join the client sends its profile; the host is
  authoritative while you play; at every change that matters (a purchase, a race result, entering your home) and every 60 s it
  sends your profile back, and your PC saves it. So your money and bikes are always on your own PC, whoever hosted.
  Honest limit: a host could edit a guest's profile in that session; fine among friends. **Hosted (5b):** the profiles live on the
  server and the client keeps a read-only copy.
- **Code moves (stage 0, PRODUCTION), behaviour unchanged for one player:**
  - the wallet (today a game-instance subsystem with one wallet) becomes `UMXWalletComponent` on the `APlayerState`, replicated
    to its owner only (`COND_OwnerOnly`); the mutating calls (`AddMoney`, `Purchase`, `AwardRaceFinish`, `AwardHoleshot`, bets)
    become server-only. A purchase from a client is a server RPC that the server checks (price, funds, standing at the buy point).
  - VEHICLES / DRIVE call the pay functions on the server with the player state, not "the player" by reflection.
  - the phone stays local UI; its buttons become server requests. `MXFacts` reads the local player's replicated data.
  - `UMXProfileSave` becomes `FMXPlayerProfile` (same fields + PlayerId + Version) so the same struct is the save file, the
    join payload and the server's record.

## 9. The private home (PRODUCTION)

Johnny: "maybe everyone shares the same house and is alone when at the house or the one near it. so that everyone can have a safe
zone for saving parts and things that are acquired". The home base, and the mansion once bought, is a private instance per player:
the same place for everyone, but there you only see yourself and your own things. Physics side: inside a private zone the server
stops relaying other riders' snapshots and contact events to you (relevance = 0), so nobody can ride into you there.

- **Zones:** an `AMXPrivateZone` box per property: the home base lot and the mansion lot (bounds from ROADS/TOWN's home and
  property data, ~5 m past the fences). The mansion zone is private only for players who own it; for everyone else it is the
  ordinary world with a "for sale" sign.
- **What you see inside:** the house, garage and grounds are level geometry, the same for all. Everything that is *yours* (the
  bikes in the garage, your parked truck / van, parts on the shelves, the "sold" look of your mansion) is an actor owned by your
  player state with `bOnlyRelevantToOwner`, UE's built-in owner-only relevance: other players' machines never receive it, so
  there is nothing of theirs to hide and nothing to cost them frames.
- **Enter / leave:** the server tests each player against the zones twice a second and sets a replicated `bInPrivateZone` on the
  player state. Riders and vehicles of other players are not relevant to you while either of you is in a private zone (the
  pawn's `IsNetRelevantFor`). Leaving: others fade in over 1 s, and if someone is standing on your way out, contact with them is
  off for 3 s, so nobody spawns into anybody. AI traffic and police stay out of the zones (WORLD LIFE: no route through them).
- **Items and the garage (the swap rule; the stores + inventory plan builds on it):** a swap or fit is a server request, accepted only when
  you are in your own home zone, or within 5 m of your own truck / van with the item loaded in it. Owned bikes park in the home
  garage's slots (ROADS/TOWN's garage; 8 shown, the rest in a list on the garage screen).
- **Saving:** entering your home zone is a save point (the server sends your profile back, section 8).
- **Cost:** a client draws only its own garage contents; the server keeps one set per player in memory (small: transforms and
  ids), and nothing in a private zone is sent to anyone else.

## 10. Stages

| Stage | What | Done when |
|---|---|---|
| 0 Ready | Remove the 9 `GetPlayerPawn(0)`-style calls from gameplay; move the AI-relevant statics into a per-sim struct; the bike, settings and timing components per pawn. PRODUCTION: the wallet onto the player state (server-only changes), `FMXPlayerProfile` + a stable player id, `MXClock` on the server's time, single player = a 1-player listen server | AK references bit for bit; one player plays exactly as today (money, phone, buying the mansion, the p10_money check passes) |
| 1 Two bikes on LAN | Host / Join page (LAN session search), the profile sent at join and back on change; listen server, 2 players on one venue: snapshots, proxies, interpolation, extrapolation; no contact | 2 PCs ride Aztec together; a remote bike looks smooth at 100 ms ping (and at 200 ms with 2 % loss, using the `net PktLag` / `PktLoss` console commands) |
| 2 Contact | Proxy collision + both-sides impulses, crashes | a side-by-side bump moves both bikes; no "sent to the moon" at 200 ms |
| 3 Racing | Server timing, gate drop on server time, AI racers on the server, race rulesets | an 8-player LAN race, finish order and laps match the server's |
| 4 Open world | Traffic, people, props on the server; ruts converge; join gets the rut layer; private home instance | 4 players free-ride MXWorld for 30 min |
| 5 Hosted | Dedicated server build (no rendering; heightfield and traced grounds), relevancy, the Best Whip / race events online | a hosted 16-player race event |

## 11. Best Whip contest scoring (PHYSICS + VEHICLES)

The score comes from the bike's real attitude in the air (`v2/MXBWhipScore.h`, UE-free, run by the harness's `whip` mode), so it
works the same for players and AI and can be checked by the server from the snapshots:

- **Whip**: the peak lean (roll from upright) and the peak tail-out (heading off the flight path) in the air.
- **Hang time**: the airtime from takeoff to touchdown.
- **Bring-back**: the lean and tail-out left at touchdown, and how early before touchdown the bike was back under 15 deg.
- **Clean landing**: no crash within 1 s of touchdown; a crash scores 0.

The weights are in the header and printed by the harness. VEHICLES runs the event: the jump, the attempts, the field and the
results on the phone.
