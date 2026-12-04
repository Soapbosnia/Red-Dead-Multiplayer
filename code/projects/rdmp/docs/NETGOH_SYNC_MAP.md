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
| +0x200 | vec3 (3 floats) | 96 | BlipInfo: vec3 (node built with offset 0x200); apply (vfunc +0x1f0, while netobj +0x5cc bit 0x10): a target point: the clone is pushed there by velocity (FUN_140ac97d0) within 5 m, else moved there in one step |
| +0x240 | uint, n bits | 20 | SyncData group (health, hogtie, blip, visibility…) starts; Health group (SyncData): 20-bit value; apply: health comp +0x150 flags; 0x40 = dead (a change to 0x40 runs the death, FUN_140ae1760) |
| +0x244 | float | 32 | Health: health (float); apply: health comp +0x20 (> 0 FUN_140ae63f0, else FUN_140ae66d0) |
| +0x248 | float | 32 | Health: max health? (float); apply: health comp +0x1c (max) |
| +0x250 | uint, n bits | 9 |  |
| +0x254 | u32 / handle | 32 | apply: motion+0xaa8->+0x50 +0x24 (a target actor id) |
| +0x258 | u32 / handle | 32 | BlipInfo |
| +0x260 | u32 / handle | 32 | apply: killer / source actor for the +0x264 / +0x268 record (map DAT_1422e9a60) |
| +0x264 | uint, n bits | 8 |  |
| +0x268 | ranged float | ? |  |
| +0x26d | bool (1 bit) | 1 | BlipInfo flag |
| +0x270 | bool (1 bit) | 1 | Health: flag; apply: 0 = cancel the actor's ragdoll (+0xb0 +0x916 bit5, FUN_140addc40) |
| +0x271 | bool (1 bit) | 1 | Health: flag; apply: health comp +0x174 (set runs FUN_140ade3c0) |
| +0x273 | bool (1 bit) | 1 | apply: actor +0x144 bit28 |
| +0x274 | bool (1 bit) | 1 | apply: motion +0xc8a |
| +0x277 | bool (1 bit) | 1 | Hogtie flag |
| +0x27c | u32 / handle | 32 | Hogtie; apply: hogtie / grab: motion+0xaa8->+0x40 state 0xc |
| +0x280 | u32 / handle | 32 | Hogtie |
| +0x284 | u32 / handle | 32 | Hogtie; apply: hogtie: FUN_140d0b3a0(grab comp, actor, +0x277) |
| +0x288 | u32 / handle | 32 | Hogtie; apply: hogtie: grab comp +0x6c |
| +0x28c | u8 | 8 | Hogtie (u8); apply: hogtie: grab state 3 / 4 / 5 (being carried) or 6 |
| +0x28d | u8 | 8 | Hogtie (u8); apply: hogtie: 13 = hogtied (grab state 0xd, FUN_140d09b20) |
| +0x298 | float | 32 | SlowChangeData / Visibility |
| +0x29c | float | 32 | SlowChangeData / Visibility |
| +0x2a0 | float | 32 | SlowChangeData / Visibility |
| +0x2a4 | ranged float | ? | Blinking |
| +0x2ac | s16 | 16 |  |
| +0x2ae | uint, n bits | 2 | Blinking |
| +0x2b0 | float | 32 |  |
| +0x2b4 | float | 32 |  |
| +0x2b8 | float | 32 |  |
| +0x2bc | u32 / handle | 32 | apply: actor+0xc8 +0xbc8 (face / variation hash, FUN_140dfaf40) |
| +0x2c0 | ranged float | ? | aim: target point x; used by remote shots: a clone's bullet flies from its weapon to this point (FUN_1402ffd30) |
| +0x2c4 | ranged float | ? | aim: target point y |
| +0x2c8 | ranged float | ? | aim: target point z |
| +0x2d0 | angle (-pi..pi) | ? | aim: angle (aim comp +0x370); measured: changes while aiming (aim angle) |
| +0x2d8 | angle (-pi..pi) | ? | aim: angle (aim comp +0x388) |
| +0x2e0 | ranged float | ? | aim: +0x404; apply: aim comp +0x404 (when +0x300) |
| +0x2e4 | ranged float | ? | aim: +0x400; apply: aim comp +0x400 (when +0x300) |
| +0x2e8 | ranged float | ? | aim blend +0x5b8; apply: aim comp +0x5b8, clamped 0..1 (when +0x2fe) |
| +0x2ec | ranged float | ? | aim blend +0x5c4; apply: aim comp +0x5c4 (when +0x2fe) |
| +0x2f0 | ranged float | ? | aim blend +0x5bc; apply: aim comp +0x5c0, clamped 0..1 (when +0x2fe) |
| +0x2f4 | u32 / handle | 32 | aim target net id; apply: aim comp +0x5dc target (+0x5e0 = 4 on change) |
| +0x2fd | bool (1 bit) | 1 | motion +0xc8c; measured: 1 while the weapon is raised (aim) |
| +0x314 | u32 / handle | 32 | measured: a handle / id set in cover, cleared on leaving |
| +0x324 | u32 / handle | 32 |  |
| +0x334 | 48-bit value | 48 |  |
| +0x368 | bool (1 bit) | 1 | measured: 1 in cover |
| +0x369 | bool (1 bit) | 1 | measured: 1 in cover |
| +0x36a | bool (1 bit) | 1 |  |
| +0x36b | bool (1 bit) | 1 |  |
| +0x36c | u8 | 8 | measured: 1 in cover |
| +0x374 | u32 / handle | 32 | block +0x374 (FUN_140494130); measured: idle noise (swaps with +0x37c); apply: weapon in hand (hash): FUN_14033dc70 / FUN_140340400 on the inventory (actor+0x70); kind 1 only, every 30 frames |
| +0x378 | u32 / handle | 32 | weapon slots (WeaponData / "WeaponSlot%02d", FUN_140498a40), +0x374..+0x394; apply: weapon slots 1..8 (hashes, +0x378..+0x394): given with FUN_14033dcd0 when missing |
| +0x37c | u32 / handle | 32 | measured: idle noise |
| +0x380 | u32 / handle | 32 |  |
| +0x384 | u32 / handle | 32 |  |
| +0x388 | u32 / handle | 32 |  |
| +0x38c | u32 / handle | 32 |  |
| +0x390 | u32 / handle | 32 |  |
| +0x394 | u32 / handle | 32 |  |
| +0x399 | u8 | 8 | apply: per-slot bits (slot i = bit i) -> item +0xac bit3 and +0x9ba (shown / holstered) |
| +0x39b | bool (1 bit) | 1 | apply: 1 = do not draw +0x374 |
| +0x39c | bool (1 bit) | 1 | measured: idle noise |
| +0x3a0 | u32 / handle | 32 | block +0x3a0 (FUN_140494320); apply (FUN_140494ff0): held item 1 (hash), drawn with FUN_14033bdc0 when +0x3ba |
| +0x3a4 | u32 / handle | 32 | apply: held item 2 (hash) |
| +0x3b0 | u32 / handle | 32 | apply: **component visibility mask** -> FUN_140ac8a70(actor) +0x114 (hands, hat, clothes); 0 when the block is absent |
| +0x3bc | float, 16-bit quantized | 16 | locomotion: blend (loco +0x1744); apply: loco comp +0x1748 (only when netobj +0x7e4) |
| +0x3c0 | float, 16-bit quantized | 16 | locomotion: loco +0x1754; apply: loco comp +0x1754 (only when netobj +0x7e4) |
| +0x3c4 | float, 16-bit quantized | 16 | locomotion: heading; measured: heading (rad), follows turning; apply: heading -> motion +0xacc (+0xc6d = 1) or FUN_140cf8230(loco, h); |h| < 0.031 -> 0 |
| +0x3c8 | float, 16-bit quantized | 16 | locomotion: move direction (inputs +0x320); measured: move direction (rad); apply: inputs +0x320 (0 on a mount) |
| +0x3cc | ranged float | ? | locomotion: speed override (inputs +0x314); apply: inputs +0x314 with +0x33e bit6 (when +0x3dd) |
| +0x3d0 | float | 32 | locomotion: loco +0x17d4; apply: loco comp +0x17d4 |
| +0x3d4 | float | 32 | locomotion: speed (modes 2/3); apply: inputs +0x32c (modes 2 / 3, when +0x3da) |
| +0x3d8 | uint, n bits | 3 | locomotion: mode (1 gait, 2/3 speed); apply: 1 = gait -> inputs +0x33c, motion +0xac4; 2 = speed (+0x340 bit2); 3 = speed (+0x340 bit1) |
| +0x3d9 | uint, n bits | 3 | locomotion: gait; measured: gait 0 stand, 1 walk, 4 sprint; apply: gait 0 also sets the position dead zone netobj +0x148 = 0.15 m and loco +0x2406 bit6 |
| +0x3db | bool (1 bit) | 1 | locomotion: crouch; measured: crouch, 1 in cover; apply: inputs +0x33e bit4 |
| +0x3de | bool (1 bit) | 1 | locomotion: loco +0x240b; apply: loco comp +0x240b |
| +0x3e0 | float, 16-bit quantized | 16 | driving block (FUN_1404924d0); apply (FUN_140495330, driver of a vehicle): steering, eased into +0x3e4 at 2 / s -> vehicle +0x20 / +0xb8 |
| +0x3e8 | float, 16-bit quantized | 16 | apply: throttle -> vehicle +0x14 / +0xbc |
| +0x3ec | float, 16-bit quantized | 16 | apply: brake -> vehicle +0x18 / +0xc0 |
| +0x3f4 | float, 16-bit quantized | 16 |  |
| +0x3f8 | float, 16-bit quantized | 16 | apply: vehicle +0xe44 |
| +0x3fc | float | 32 | apply: vehicle +0x1c / +0xc4 |
| +0x400 | u32 / handle | 32 | apply: an angle turned into a bone rotation on the vehicle (when +0x409) |
| +0x404 | int, n bits | 3 | apply: gear (FUN_14054ba80 on change) |
| +0x405 | int, n bits | 4 | apply: FUN_140aa1280(engine, value) |
| +0x406 | bool (1 bit) | 1 | apply: vehicle +0x20 -> +0x36 |
| +0x407 | bool (1 bit) | 1 |  |
| +0x40a | bool (1 bit) | 1 | apply: vehicle flags +0xcc0 bit1 |
| +0x40b | bool (1 bit) | 1 | apply: vehicle flags +0xcc0 bit3 |
| +0x40c | bool (1 bit) | 1 | apply: vehicle flags +0xcc0 bit4 |
| +0x40d | bool (1 bit) | 1 | apply: FUN_140521c60 on change (+0xcc0 bit5) |
| +0x40e | bool (1 bit) | 1 | apply: vehicle +0x31f |
| +0x40f | bool (1 bit) | 1 | apply: vehicle +0x320 |
| +0x410 | u32 / handle | 32 | vehicle block (FastChange); apply (FUN_140495820): vehicle net id; the clone is put into seat +0x420 (FUN_14053f850) |
| +0x414 | u32 / handle | 32 | apply: train / cart slot placement (with +0x421, FUN_14051fc90) |
| +0x418 | u32 / handle | 32 | apply: placement value (FUN_140542630) |
| +0x41c | float | 32 | apply: placement value (FUN_140542630) |
| +0x420 | s8 | 8 | apply: seat index |
| +0x421 | u8 | 8 | apply: train car / slot |
| +0x424 | bool (1 bit) | 1 | apply: 1 = in the vehicle; re-placed when > 10 m off, steered back when > 0.01 m |
| +0x427 | bool (1 bit) | 1 |  |
| +0x428 | u32 / handle | 32 | mount block; apply (FUN_140493320): mount net id (horse / vehicle to get on) |
| +0x434 | uint, n bits | 5 | apply: mount seat |
| +0x435 | int, n bits | 5 |  |
| +0x436 | uint, n bits | 3 | apply: mount state 1..5 (1 = mount comp FUN_140d0da50, 2 = FUN_140d109c0); after 61 frames of not getting on, warps into the seat (FUN_140257040) |
| +0x437 | u8 | 8 | apply: mount comp +0x20 |
| +0x43b | bool (1 bit) | 1 |  |
| +0x440 | bool (1 bit) | 1 | apply: mount comp +0x41 / +0xe0 |
| +0x444 | u32 / handle | 32 | **hitch** (the gather-side "mount" label was wrong): post / hitch net id (HitchData; FUN_140530d50 hitches, FUN_140adedb0 unhitches) |
| +0x44c | uint, n bits | 5 | hitch slot (was labelled "mount: seat") |
| +0x451 | uint, n bits | 3 | action list: count; measured: action count |
| +0x452 | bool (1 bit) | 1 | motion+0xaa8->+0x80 +0x555 bit0; apply: crouch state while action 0x2a is in the list (FUN_140d02120) |
| +0x454 | uint, n bits | 6 | action list: 8 action indices; measured: action ids: 0x23 sprint, 0x2a aim, 0x1d reload, 0x09 cover; apply: inputs int[id] = 1 per id; id 2 = crouch on, none of 2 / 0x2a = crouch off |
| +0x455 | uint, n bits | 6 | measured: 2nd action (0x2a while aiming and firing) |
| +0x456 | uint, n bits | 6 |  |
| +0x457 | uint, n bits | 6 |  |
| +0x458 | uint, n bits | 6 |  |
| +0x459 | uint, n bits | 6 |  |
| +0x45a | uint, n bits | 6 |  |
| +0x45b | uint, n bits | 6 |  |
| +0x464 | u32 / handle | 32 | apply (FUN_1404ed1b0): FUN_1404ece70 (when +0x473) |
| +0x468 | float | 32 |  |
| +0x46c | float | 32 |  |
| +0x470 | uint, n bits | 2 |  |
| +0x471 | u8 | 8 |  |
| +0x474 | bool (1 bit) | 1 |  |
| +0x475 | bool (1 bit) | 1 |  |
| +0x476 | bool (1 bit) | 1 |  |
| +0x478 | u16, n bits | 4 | apply: behaviour state-machine state index (switches with FUN_140b3d120) |
| +0x47a | u16, n bits | 10 | apply: brain +0x928 (sub-state) |
| +0x480 | vec3 (3 floats) | 96 | apply (FUN_1404f0670, while +0x4a1): move-to goal -> behaviour set +0xbd0..; owner side replays it 10 frames after taking ownership (+0x4a8) |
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
| +0x4b0 | vec3 (3 floats) | 96 | apply (FUN_1404edd70): attach / sit on an object, offset vec3 |
| +0x4c0 | vec3 (3 floats) | 96 |  |
| +0x4d4 | u32 / handle | 32 |  |
| +0x4dc | uint, n bits | 4 |  |
| +0x4dd | bool (1 bit) | 1 |  |
| +0x4e3 | bool (1 bit) | 1 |  |
| +0x4f0 | u32 / handle | 32 | apply: AI cover point id (resolved into +0x4f4; AI actors only) |
| +0x4f8 | s8 | 8 |  |
| +0x4f9 | uint, n bits | 3 |  |
| +0x4fc | float | 32 | measured: cover direction (rad), set in cover; apply (FUN_1404ee8b0, remote player): controller +0xab4 |
| +0x500 | ranged float | ? | measured: cover position along the cover (0..1?); apply: controller +0xac0 |
| +0x504 | ranged float | ? | apply: controller +0xa78 |
| +0x508 | u32 / handle | 32 | measured: cover handle / id; apply: rotation built by FUN_1404464c0 -> FUN_14056c090 (enter cover) |
| +0x50c | u32 / handle | 32 | apply: rotation -> controller +0x990 |
| +0x510 | uint, n bits | 2 | measured: cover value 2; apply: FUN_14056c090 mode |
| +0x511 | uint, n bits | 3 | measured: cover state 3 in, 4 leaving; apply: controller +0xada; 2 = move direction cleared |
| +0x512 | uint, n bits | 4 | apply: controller +0xad8 |
| +0x514 | bool (1 bit) | 1 |  |
| +0x515 | bool (1 bit) | 1 |  |
| +0x516 | bool (1 bit) | 1 |  |
| +0x520 | u32 / handle | 32 | apply (FUN_1404eeef0): **ladder** id (world object pool DAT_142ac50a0+0x1d4d8); the clone is placed at its centre + +0x530 and attached (FUN_1405687b0) |
| +0x530 | vec3 (3 floats) | 96 | apply: ladder offset |
| +0x540 | float | 32 | apply: height on the ladder -> climb speed loco +0x17ac (+-0.05 m dead band) |
| +0x547 | bool (1 bit) | 1 | apply: ladder flag |
| +0x550 | u32 / handle | 32 | apply (FUN_1404ef6a0): climb object 1 (same pool, attach with offset +0x560, FUN_140566a60) |
| +0x554 | u32 / handle | 32 | apply: climb object 2 (FUN_140566a60 + FUN_140567020) |
| +0x558 | float | 32 | apply: position on the climb object -> comp +0x168, climb speed 1.5 / 4.7 |
| +0x560 | vec3 (3 floats) | 96 | apply: climb offset |
| +0x574 | bool (1 bit) | 1 | apply: on climb object 2 |
| +0x575 | bool (1 bit) | 1 | apply: FUN_140566a60 flag |
| +0x577 | bool (1 bit) | 1 |  |
| +0x578 | bool (1 bit) | 1 |  |
| +0x579 | bool (1 bit) | 1 |  |
| +0x57c | bool (1 bit) | 1 |  |
| +0x584 | u32 / handle | 32 |  |
| +0x588 | s32 | 32 |  |
| +0x58c | float | 32 |  |
| +0x590 | bool (1 bit) | 1 |  |
| +0x5a1 | bool (1 bit) | 1 | player: playerInfo +0x440; apply: netobj +0x5cd / +0x5ce |
| +0x5a2 | bool (1 bit) | 1 | player: playerInfo +0x441 |
| +0x5a3 | bool (1 bit) | 1 | player: flag (playerInfo +0x3bc bit5); apply: FUN_140b1ddc0 argument |
| +0x5a4 | uint, n bits | 2 | player: aim state (playerInfo +0x410 -> +0x14); measured: aim state 0 / 2 (= playerInfo +0x410 -> +0x14); apply: netobj +0x5d0; non-zero passed to the mount's brain |
| +0x5a8 | u32 / handle | 32 | player: playerInfo +0x110 via FUN_14036b9c0; apply: **an actor id whose brain is driven** (FUN_140b1ddc0(brain+0x120), +0x15cc bit 0x200): the ridden horse, not a weapon |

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

## How a clone applies the fields (2026-12-04, read from the decompiled appliers)
The per-field effects are in the table above ("apply: ..."). The flow, per frame:

**Entry: vfunc +0x20, FUN_140496980(netobj, net manager)**
* It runs only while the actor exists (entity vfunc +0x198).
* **Half rate when far:** netobj +0x156 = actor +0x112 bit6. While it is clear, the apply runs only every other frame
  (frame parity).
* It first stores whether the actor is alive in netobj +0x36e bit0 (health comp +0x2c > 0).
* Then it calls the sub-appliers in this order:
  1. +0x200 FUN_140495e20: health, hogtie, death, variation;
  2. +0x428 FUN_140493320: mount;
  3. +0x374 FUN_140494c20: weapons;
  4. +0x3a0 FUN_140494ff0: held items and the **component mask**;
  5. +0x410 FUN_140495820: vehicle seat;
  6. +0x3e0 FUN_140495330: vehicle driving;
  7. hitch (+0x444 / +0x44c, inline);
  8. +0x520 FUN_1404eeef0 (ladder) and +0x550 FUN_1404ef6a0 (climbing), when the actor is not on a mount;
  9. +0x460 FUN_1404ed1b0: behaviour state machine;
  10. +0x310 FUN_1404b93b0: called with the net manager +0xc0, not the actor;
  11. PlayerActorData (+0x5a1..+0x5a8, inline): drives the ridden horse's brain;
  12. vfunc +0x1f0 FUN_1404f3550: blip and move-to point;
  13. controller +0xb97 bit0 = netobj +0x43c;
  14. attach, FUN_1404b6f10 (skipped while netobj +0x5cc bit 0x10 or the ladder / climb flags are set).
* Most sub-appliers run only for a clone (actor +0x118 bit1 clear).
* +0x118 bit0 picks the branch: player or AI.
  - **A remote player is +0x118 & 3 = 1.** Its cover goes through the character controller.
  - AI actors use a cover point and a behaviour instead.
* Heavy blocks run every 30 frames, or at once when their "present" byte is set: weapons (+0x398 / +0x39c) and held
  items (+0x3bb / +0x3b9).

**Feeder: FUN_1404971d0(actor, inputs, ctx)**, after the brain, every frame. These are the clone's behaviour inputs.
* Hitched (+0x44d): inputs +0x41e bit5, and nothing else.
* Riding: the rider's inputs +0x3e0..+0x40c get the **horse's own netobj driving block** plus the rider's gait, mode,
  crouch and speed. A clone rider steers its horse from the horse's synced controls.
* Then, in order:
  1. mount FUN_140493870, which runs the mount behaviour at behaviour set +0x1d50 / +0x1db0;
  2. locomotion FUN_140493e80 (+0x3bc);
  3. aim FUN_140494a50 (+0x2c0);
  4. goal FUN_1404f0670 (+0x460). It also runs the attach-to-object block (+0x4b0) and the cover block (+0x4f0).
* Actions: inputs int[id] = 1 for each id in +0x454.
  - Crouch: id 2 turns it on. While id 0x2a is in the list, it takes +0x452. With neither, it turns off.
  - +0x453 bit0 sets the one-shot "UNDRFIRE" (inputs +400).
* Owner side, after taking ownership: the actor replays the previous owner's move-to goal (+0x480..) for 10 frames
  (counter +0x4a8).

**Position and heading blenders (vfuncs +0x138 FUN_1404f1440 and +0x140 FUN_1404f1c70).** This is what to copy
against sliding.
* **Prediction:** target = synced position + velocity x dt, with dt clamped to 0..1 s. Velocity is used only while
  vfunc +0x168 allows it.
* **Dead zone:** an error up to max(0.01 m, netobj +0x148) is not corrected at all.
  - **The locomotion applier sets +0x148 = 0.15 m when the remote player stands (gait 0, mode 1), and 0 otherwise.**
  - A standing clone is never nudged for less than 15 cm. That is the console's answer to idle foot sliding.
* **Snap:** at an error ≥ |velocity| + 2.5 m (netobj +0x14c).
* **Otherwise the correction is spread over N frames.**
  - T = clamp(dt + 0.5 x error, 0.3 s, 1 s); N = max(5, fps x T).
  - Each frame moves error / N (step +0x110..+0x11c, frames left +0x150).
  - A 10 cm error is corrected over 0.3 s; a 1 m error over about 0.6 s.
* **Heading:** the synced orientation is rotated by angular velocity x dt.
  - The error angle snaps when it is under 0.001 rad or at least π/2.
  - Otherwise T = clamp(dt + 0.2 x angle, 0.3, 1) s, N = max(5, fps x T), per-frame step +0x120..+0x128, frames left
    +0x152.
  - netobj +0xb5 = yaw only.
* **Vehicles:** attaching to a vehicle clears both counters (+0x150 / +0x152). A vehicle seat re-places the clone past
  10 m.
* **Mount:** a clone that has not got on within 61 frames is warped into the seat.

**What this means for our sync**
* **Turning the apply (vfunc +0x20) back on needs these fields carried:**
  - Health: +0x240 / +0x244 / +0x248. Without them it kills the clone.
  - The component mask +0x3b0: hands, hat and clothes. This is the console's clothes sync.
  - The weapon block +0x374..+0x39c.
  - PlayerActorData.
* **Foot sliding:** our correction should copy the blender above.
  - No correction under 15 cm while the remote player stands.
  - Spread a correction over 0.3..1 s (at least 5 frames), not a fixed share per frame.
  - Snap past |velocity| + 2.5 m.
* **Cover for a remote player** is applied straight onto the character controller from +0x4fc..+0x512 (FUN_14056c090
  enters cover, FUN_14056c010 leaves it). There is no AI cover search.
* **Ladders, climbing, vehicles, mounts and hitching** each have their own applier. They place or attach the clone
  directly, so these states need no animation matching.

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
