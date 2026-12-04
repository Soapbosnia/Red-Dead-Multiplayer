# The NetGOHActor sync map (2026-12-04)

Every field the console game syncs for a networked actor: the leaves of the sync tree FUN_14049a080 builds into
DAT_142b586f0 (dumped at runtime by [debug] synctree_dump=1, src/game/synctree.cpp; raw dump of 264 nodes kept in
re/out). Offset = byte offset in the NetGOHActor (0x7f0 bytes); the owner gathers the actor into these fields
(FUN_140490940 and sub-gatherers), the sync tree serialises them, the clone side applies them. Names come from the
gather code (re/NOTES.md "Leftover network-player code") where known; blank = not identified yet.

Encodings by leaf vtable: bool 141d69aa0; u32 141d69dd8; s32 141d69e60; n-bit uint 141d69fd8 / 141d6a0e8 / 141d6a170;
n-bit int 141d6a060; u8 141d69bb8; s8 141d69c40; u16 141d69cc8; s16 141d69d50; float 141d6a498; 16-bit float 141d6a6d0;
ranged float 141d6a520 (range at node +0x30 / +0x34); angle 141d6a5a8 (-pi..pi); vec3 141d6a758; transform 141d6a968.

202 fields. Union of their bytes = what a full sync has to carry.

| offset | type | bits | meaning |
|---|---|---|---|
| +0x02c | u32 / handle | 32 | owner / object ids (movable base) |
| +0x030 | s32 | 32 |  |
| +0x058 | uint, n bits | 3 |  |
| +0x090 | transform (position + orientation) | 150 | transform (position + orientation), 150 bits; measured: changes every frame while moving / turning |
| +0x0e0 | vec3 (3 floats) | 96 | velocity; measured: holds a world position (x, y, z), written rarely (seen once, in reload); not the velocity |
| +0x100 | uint, n bits (array?) | 4 | measured: 1 -> 2 on reload |
| +0x157 | bool (1 bit) | 1 | "use net velocity" flag (the controller moves a clone by +0xd0 when set); measured: set while moving |
| +0x190 | vec3 (3 floats) | 96 | attach block |
| +0x1a0 | vec3 (3 floats) | 96 | attach offset |
| +0x1b8 | u32 / handle | 32 |  |
| +0x1bc | u32 / handle | 32 |  |
| +0x1c8 | u32 / handle | 32 |  |
| +0x1d0 | u32 / handle | 32 |  |
| +0x1d8 | u16 | 16 |  |
| +0x1da | s8 | 8 |  |
| +0x1dc | bool (1 bit) | 1 |  |
| +0x200 | vec3 (3 floats) | 96 | weapon / lasso / mount block: vec3; BlipInfo: vec3 (node built with offset 0x200) |
| +0x240 | uint, n bits | 20 | SyncData group (health, hogtie, blip, visibility…) starts; Health group (SyncData): 20-bit value |
| +0x244 | float | 32 | Health: health (float) |
| +0x248 | float | 32 | Health: max health? (float) |
| +0x250 | uint, n bits | 9 |  |
| +0x254 | u32 / handle | 32 |  |
| +0x258 | u32 / handle | 32 | BlipInfo |
| +0x260 | u32 / handle | 32 |  |
| +0x264 | uint, n bits | 8 |  |
| +0x268 | ranged float | ? |  |
| +0x26d | bool (1 bit) | 1 | BlipInfo flag |
| +0x270 | bool (1 bit) | 1 | Health: flag |
| +0x271 | bool (1 bit) | 1 | Health: flag |
| +0x273 | bool (1 bit) | 1 |  |
| +0x274 | bool (1 bit) | 1 |  |
| +0x277 | bool (1 bit) | 1 | Hogtie flag |
| +0x27c | u32 / handle | 32 | Hogtie |
| +0x280 | u32 / handle | 32 | Hogtie |
| +0x284 | u32 / handle | 32 | Hogtie |
| +0x288 | u32 / handle | 32 | Hogtie |
| +0x28c | u8 | 8 | Hogtie (u8) |
| +0x28d | u8 | 8 | Hogtie (u8) |
| +0x298 | float | 32 | SlowChangeData / Visibility |
| +0x29c | float | 32 | SlowChangeData / Visibility |
| +0x2a0 | float | 32 | SlowChangeData / Visibility |
| +0x2a4 | ranged float | ? | Blinking |
| +0x2ac | s16 | 16 |  |
| +0x2ae | uint, n bits | 2 | Blinking |
| +0x2b0 | float | 32 |  |
| +0x2b4 | float | 32 |  |
| +0x2b8 | float | 32 |  |
| +0x2bc | u32 / handle | 32 |  |
| +0x2c0 | ranged float | ? | aim: target point x; used by remote shots: a clone's bullet flies from its weapon to this point (FUN_1402ffd30) |
| +0x2c4 | ranged float | ? | aim: target point y |
| +0x2c8 | ranged float | ? | aim: target point z |
| +0x2d0 | angle (-pi..pi) | ? | aim: angle (aim comp +0x370); measured: changes while aiming (aim angle) |
| +0x2d8 | angle (-pi..pi) | ? | aim: angle (aim comp +0x388) |
| +0x2e0 | ranged float | ? | aim: +0x404 |
| +0x2e4 | ranged float | ? | aim: +0x400 |
| +0x2e8 | ranged float | ? | aim blend +0x5b8 |
| +0x2ec | ranged float | ? | aim blend +0x5c4 |
| +0x2f0 | ranged float | ? | aim blend +0x5bc |
| +0x2f4 | u32 / handle | 32 | aim target net id |
| +0x2fd | bool (1 bit) | 1 | motion +0xc8c; measured: 1 while the weapon is raised (aim) |
| +0x314 | u32 / handle | 32 | measured: a handle / id set in cover, cleared on leaving |
| +0x324 | u32 / handle | 32 |  |
| +0x334 | 48-bit value | 48 |  |
| +0x368 | bool (1 bit) | 1 | measured: 1 in cover |
| +0x369 | bool (1 bit) | 1 | measured: 1 in cover |
| +0x36a | bool (1 bit) | 1 |  |
| +0x36b | bool (1 bit) | 1 |  |
| +0x36c | u8 | 8 | measured: 1 in cover |
| +0x374 | u32 / handle | 32 | block +0x374 (FUN_140494130); measured: idle noise (swaps with +0x37c) |
| +0x378 | u32 / handle | 32 | weapon slots (WeaponData / "WeaponSlot%02d", FUN_140498a40), +0x374..+0x394 |
| +0x37c | u32 / handle | 32 | measured: idle noise |
| +0x380 | u32 / handle | 32 |  |
| +0x384 | u32 / handle | 32 |  |
| +0x388 | u32 / handle | 32 |  |
| +0x38c | u32 / handle | 32 |  |
| +0x390 | u32 / handle | 32 |  |
| +0x394 | u32 / handle | 32 |  |
| +0x399 | u8 | 8 |  |
| +0x39b | bool (1 bit) | 1 |  |
| +0x39c | bool (1 bit) | 1 | measured: idle noise |
| +0x3a0 | u32 / handle | 32 | block +0x3a0 (FUN_140494320) |
| +0x3a4 | u32 / handle | 32 |  |
| +0x3b0 | u32 / handle | 32 |  |
| +0x3bc | float, 16-bit quantized | 16 | locomotion: blend (loco +0x1744) |
| +0x3c0 | float, 16-bit quantized | 16 | locomotion: loco +0x1754 |
| +0x3c4 | float, 16-bit quantized | 16 | locomotion: heading; measured: heading (rad), follows turning |
| +0x3c8 | float, 16-bit quantized | 16 | locomotion: move direction (inputs +0x320); measured: move direction (rad) |
| +0x3cc | ranged float | ? | locomotion: speed override (inputs +0x314) |
| +0x3d0 | float | 32 | locomotion: loco +0x17d4 |
| +0x3d4 | float | 32 | locomotion: speed (modes 2/3) |
| +0x3d8 | uint, n bits | 3 | locomotion: mode (1 gait, 2/3 speed) |
| +0x3d9 | uint, n bits | 3 | locomotion: gait; measured: gait 0 stand, 1 walk, 4 sprint |
| +0x3db | bool (1 bit) | 1 | locomotion: crouch; measured: crouch, 1 in cover |
| +0x3de | bool (1 bit) | 1 | locomotion: loco +0x240b |
| +0x3e0 | float, 16-bit quantized | 16 | driving block (FUN_1404924d0) |
| +0x3e8 | float, 16-bit quantized | 16 |  |
| +0x3ec | float, 16-bit quantized | 16 |  |
| +0x3f4 | float, 16-bit quantized | 16 |  |
| +0x3f8 | float, 16-bit quantized | 16 |  |
| +0x3fc | float | 32 |  |
| +0x400 | u32 / handle | 32 |  |
| +0x404 | int, n bits | 3 |  |
| +0x405 | int, n bits | 4 |  |
| +0x406 | bool (1 bit) | 1 |  |
| +0x407 | bool (1 bit) | 1 |  |
| +0x40a | bool (1 bit) | 1 |  |
| +0x40b | bool (1 bit) | 1 |  |
| +0x40c | bool (1 bit) | 1 |  |
| +0x40d | bool (1 bit) | 1 |  |
| +0x40e | bool (1 bit) | 1 |  |
| +0x40f | bool (1 bit) | 1 |  |
| +0x410 | u32 / handle | 32 | vehicle block (FastChange) |
| +0x414 | u32 / handle | 32 |  |
| +0x418 | u32 / handle | 32 |  |
| +0x41c | float | 32 |  |
| +0x420 | s8 | 8 |  |
| +0x421 | u8 | 8 |  |
| +0x424 | bool (1 bit) | 1 |  |
| +0x427 | bool (1 bit) | 1 |  |
| +0x428 | u32 / handle | 32 | mount block |
| +0x434 | uint, n bits | 5 |  |
| +0x435 | int, n bits | 5 |  |
| +0x436 | uint, n bits | 3 |  |
| +0x437 | u8 | 8 |  |
| +0x43b | bool (1 bit) | 1 |  |
| +0x440 | bool (1 bit) | 1 |  |
| +0x444 | u32 / handle | 32 | mount: net id |
| +0x44c | uint, n bits | 5 | mount: seat |
| +0x451 | uint, n bits | 3 | action list: count; measured: action count |
| +0x452 | bool (1 bit) | 1 | motion+0xaa8->+0x80 +0x555 bit0 |
| +0x454 | uint, n bits | 6 | action list: 8 action indices; measured: action ids: 0x23 sprint, 0x2a aim, 0x1d reload, 0x09 cover |
| +0x455 | uint, n bits | 6 | measured: 2nd action (0x2a while aiming and firing) |
| +0x456 | uint, n bits | 6 |  |
| +0x457 | uint, n bits | 6 |  |
| +0x458 | uint, n bits | 6 |  |
| +0x459 | uint, n bits | 6 |  |
| +0x45a | uint, n bits | 6 |  |
| +0x45b | uint, n bits | 6 |  |
| +0x464 | u32 / handle | 32 |  |
| +0x468 | float | 32 |  |
| +0x46c | float | 32 |  |
| +0x470 | uint, n bits | 2 |  |
| +0x471 | u8 | 8 |  |
| +0x474 | bool (1 bit) | 1 |  |
| +0x475 | bool (1 bit) | 1 |  |
| +0x476 | bool (1 bit) | 1 |  |
| +0x478 | u16, n bits | 4 |  |
| +0x47a | u16, n bits | 10 |  |
| +0x480 | vec3 (3 floats) | 96 |  |
| +0x494 | float | 32 |  |
| +0x498 | uint, n bits | 3 |  |
| +0x499 | uint, n bits | 3 |  |
| +0x49b | bool (1 bit) | 1 |  |
| +0x49c | float, 16-bit quantized | 16 |  |
| +0x4a0 | int, n bits | 4 |  |
| +0x4a2 | int, n bits | 2 |  |
| +0x4a3 | bool (1 bit) | 1 |  |
| +0x4a4 | uint, n bits | 2 |  |
| +0x4a5 | uint, n bits | 4 |  |
| +0x4b0 | vec3 (3 floats) | 96 |  |
| +0x4c0 | vec3 (3 floats) | 96 |  |
| +0x4d4 | u32 / handle | 32 |  |
| +0x4dc | uint, n bits | 4 |  |
| +0x4dd | bool (1 bit) | 1 |  |
| +0x4e3 | bool (1 bit) | 1 |  |
| +0x4f0 | u32 / handle | 32 |  |
| +0x4f8 | s8 | 8 |  |
| +0x4f9 | uint, n bits | 3 |  |
| +0x4fc | float | 32 | measured: cover direction (rad), set in cover |
| +0x500 | ranged float | ? | measured: cover position along the cover (0..1?) |
| +0x504 | ranged float | ? |  |
| +0x508 | u32 / handle | 32 | measured: cover handle / id |
| +0x50c | u32 / handle | 32 |  |
| +0x510 | uint, n bits | 2 | measured: cover value 2 |
| +0x511 | uint, n bits | 3 | measured: cover state 3 in, 4 leaving |
| +0x512 | uint, n bits | 4 |  |
| +0x514 | bool (1 bit) | 1 |  |
| +0x515 | bool (1 bit) | 1 |  |
| +0x516 | bool (1 bit) | 1 |  |
| +0x520 | u32 / handle | 32 |  |
| +0x530 | vec3 (3 floats) | 96 |  |
| +0x540 | float | 32 |  |
| +0x547 | bool (1 bit) | 1 |  |
| +0x550 | u32 / handle | 32 |  |
| +0x554 | u32 / handle | 32 |  |
| +0x558 | float | 32 |  |
| +0x560 | vec3 (3 floats) | 96 |  |
| +0x574 | bool (1 bit) | 1 |  |
| +0x575 | bool (1 bit) | 1 |  |
| +0x577 | bool (1 bit) | 1 |  |
| +0x578 | bool (1 bit) | 1 |  |
| +0x579 | bool (1 bit) | 1 |  |
| +0x57c | bool (1 bit) | 1 |  |
| +0x584 | u32 / handle | 32 |  |
| +0x588 | s32 | 32 |  |
| +0x58c | float | 32 |  |
| +0x590 | bool (1 bit) | 1 |  |
| +0x5a1 | bool (1 bit) | 1 | player: playerInfo +0x440 |
| +0x5a2 | bool (1 bit) | 1 | player: playerInfo +0x441 |
| +0x5a3 | bool (1 bit) | 1 | player: flag (playerInfo +0x3bc bit5) |
| +0x5a4 | uint, n bits | 2 | player: aim state (playerInfo +0x410 -> +0x14); measured: aim state 0 / 2 (= playerInfo +0x410 -> +0x14) |
| +0x5a8 | u32 / handle | 32 | player: weapon in hand (playerInfo +0x110) |

## Groups (from the builders' names and change flags)
* Movable base +0x2c..+0x1dc: ids, transform (+0x90), velocity (+0xe0), "use net velocity" (+0x157), attachment.
* SyncData (FUN_140497f40): **Health** (+0x240, +0x244, +0x248, +0x270, +0x271; change flag +0x272), **Hogtie**
  (+0x27c..+0x28d, +0x277), **BlipInfo** (+0x200 vec3, +0x258, +0x26d; flag +0x26c), **SlowChangeData** with
  Visibility (+0x298..+0x2b8) and Blinking (+0x2a4, +0x2ae; flag +0x28f).
* Aim +0x2c0..+0x300; locomotion +0x3bc..+0x3de; driving +0x3e0..+0x40f; vehicle (FastChange) +0x410..+0x427;
  mount +0x428..+0x44c; action list +0x451..+0x45b; behaviour goal / ledge / climb +0x460..+0x590;
  +0x310..+0x36c and +0x374..+0x3b0 (to identify); PlayerActorData +0x5a1..+0x5a8.

## What the netclone spike copies, against this map
The spike copied hand-picked ranges (0x200-0x210, 0x2c0-0x304, 0x3bc-0x3e0, 0x440-0x442, 0x451-0x45c, 0x460-0x5a0):
it **missed Health** (+0x240..+0x272: the clone's apply then set health 0 and flagged it dead), the movable base,
Hogtie / Visibility, driving / vehicle / mount, +0x310..+0x3b0 and **PlayerActorData** (+0x5a1..+0x5a8, which
was mislabelled 0x440). A full sync carries every field above (their bytes), not ranges.

## Which fields change per action (2026-12-04, [debug] syncwatch=1 with netclone=3, raw log re/out/syncwatch_run1.txt)
A fixed sequence on the local player (idle, walk, sprint, stop, jump, turn, aim, aim + fire, reload, cover in / out),
its owner object gathered every frame, changes counted per field (idle noise left out):
* moving: transform +0x090, "moving" +0x157, heading +0x3c4, move direction +0x3c8, gait +0x3d9 (1 / 4 / 0);
* actions +0x451 / +0x454..: sprint 0x23, aim 0x2a, reload 0x1d, cover 0x09 (jump's 0x15 is too short to catch);
* aim: angle +0x2d0, weapon raised +0x2fd, aim state +0x5a4 = 2;
* reload: +0x100 1 -> 2;
* cover: crouch +0x3db, +0x368 / +0x369 / +0x36c, id +0x314, and the +0x4f0..+0x516 block (direction +0x4fc,
  position +0x500, id +0x508, state +0x510 / +0x511): the "behaviour goal" region holds the cover state.
* **firing changes no field**: shots are not part of the actor's sync, they are events (to map next).
* Not exercised yet: damage / death, mount, vehicle, hogtie, lasso, melee, ledges / climbing.

## Events (not sync fields)
The game's network event types (names in the string table at 0x141CB9000..0x141CBD000; each is a static registry
object, e.g. RemoteLaunchEvent at 0x1422DFAD0: vt, id, name at +0x18, category +0x20, next +0x28, linked at start-up
by FUN_140034f50-style initialisers): **NetProjectile::RemoteLaunchEvent, RemoteDamageEvent, RemoteDamageFailedEvent,
RemoteDamageViewerEvent, RemoteExplosionEvent, RemoteReloadEvent, RemoteExplodeTargetEvent, RemoteThrowingEvent**;
**NetActorDeath, NetActorEvent**; NetLasso (ReleaseAndReelIn, DragDamage, Use, HandleAttachmentActor); NetDoorEvent;
NetPickup (Take, GiveItem, Invalid); NetTimeOfDay (TimeOfDay, AccelerationFactor, TOD and acceleration); NetPropEvent;
creation events; NetObjectManager / NetObjectBase ownership and DataSyncMsg plumbing; script events
(rdr2netscript::NetScriptEvent_*).

**Remote shots on the console** (FUN_140302a50, the bullet launch, with a net manager present): a clone's shot
(actor +0x118 bit1 clear) is fired locally from the clone's own weapon toward the clone's synced aim point
(NetGOHActor +0x2c0..+0x2c8, FUN_1402ffd30, which also rebuilds the launch direction); a local shot goes through
FUN_1402ff830. The outcome of hits travels as the NetProjectile Remote* events (to read next: who decides damage).
