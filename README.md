# World-Moto

Open-world gameplay systems from **MX Apex**, an in-development open-world motocross game built on Unreal Engine 5.8.

This repository holds the game-world code: AI racers and race events, traffic, pedestrians, police, wildlife, drivable trucks and vans, delivery jobs, doors, night lighting and buyable property. It is C++ written against Unreal Engine's gameplay framework.

## Status

This is a partial source release, not a buildable project.

- The motorcycle physics simulation, the player bike, the phone and wallet systems, and all game content (meshes, maps, textures, audio) are **not** included.
- Several files here include headers from those private modules (for example `v2/MXVehicleComponent.h`, `v2/MXBSim.h`, `v2/MXPhone.h`), so the code will not compile on its own.
- The code is published for reading and reuse of individual systems.

## What is here

| Folder | What it does |
|---|---|
| `Source/MyProject4/AIRiders` | AI riders that follow a racing line, scheduled race events at each track, a deterministic lap-time model for tracks nobody is near, venue riders with distance tiers, and a saved leaderboard |
| `Source/MyProject4/WorldLife` | Lane-graph traffic, pooled pedestrians, police pursuit, wildlife herds, throwable rocks, and the subsystem that switches each feature on per map |
| `Source/MyProject4/Drive` | Drivable pickups and vans, cargo, a car radio, and parts-delivery jobs with pick-up and drop-off markers |
| `Source/MyProject4/Doors` | Doors that swing open on foot, driven from instanced meshes |
| `Source/MyProject4/Night` | Street lights and lit windows that follow the world clock |
| `Source/MyProject4/Property` | A property the player can buy: house, fence, gate and sale sign |
| `Source/MyProject4/Skate` | Glue code that connects a third-party skateboarding pack to the game (the pack itself is not included) |
| `Source/MyProject4/MapTools` | Editor helpers for building venues headlessly from Python or commandlets |
| `Docs` | Design plans for multiplayer and for stores, items and inventory |
| `Prototype/mxapex_physics.js` | An early browser prototype of the bike physics, kept for reference |
| `Config` | Unreal project config (input mappings, engine and editor settings) |

## Design notes

- **Cheap at distance.** Traffic vehicles are kinematic actors moved along a lane graph, pedestrians are pooled skeletal meshes on one actor, and a track with nobody near it is simulated by a lap-time model instead of real riders.
- **Data-driven.** Lane graphs, people graphs, animal herds and vehicle specs are read from JSON files baked by offline tools.
- **Every feature has a switch.** Each world-life feature can be turned on or off from the settings menu.
- **Multiplayer-ready rules.** New code avoids "the one player" assumptions; see `Docs/MULTIPLAYER.md`.

## Requirements

Unreal Engine 5.8 and a C++ toolchain, plus your own vehicle component, clock, phone and wallet implementations to stand in for the private modules.

## License

MIT. See [LICENSE](LICENSE).
