# RDR1 PC MP mod: RE notes

## Mod code: `src/` (build with `build.bat`, output in `build\bin`)
- `RDMP.exe` launcher: starts RDR.exe suspended, injects `rdmp.dll` (CreateRemoteThread + LoadLibraryW), then resumes.
  Options: `--dll <path>`, `--game <RDR.exe>`, `--wait`, `-- <game args>`. Tested working 2026-11-12.
- `rdmp.dll`: logs to `build\bin\rdmp.log`, checks the build fingerprint (timestamp 0x673783F3 + bytes of FUN_1401ee380).
  RDR.exe loads at its preferred base 0x140000000 (no ASLR shift), so Ghidra addresses map 1:1.
- SP sandbox lead: root-script selector `FUN_1401ee380` falls back to **`$/content/sp_idle`** when `game+0x12e & 0x10` is set.
  The script override params live at 0x142b0d838/870/8a8 (0x38-byte param objects, list head 0x142ab31c8, names look hashed).

## SP sandbox boot findings (live tests)
- `sp_idle` as root script: the menu still appears (the front-end is engine UI). After Play, the save loads, then
  loadStart -> root script requested by FUN_1401ee430 -> sp_idle -> **stuck on the loading screen** (loadComplete never comes).
- UI events (logged via the UI manager *(0x142aac8b8) vtable slot 0x390 = post-event, original 0x1400EEED0):
  boot: postLoad, fileDoFreeSpaceCheck, EndLegals, MissionLoadingBrush1-3Begin, InTransitionComplete, loadComplete, setupComplete, startPadSelected
  Play: startScreenExit, mainMenuExit, enterSinglePlayer, fileStartPlayerChecks, file* save checks, fileLoadSuccess x3, fileAllFilesLoaded, loadStart, fileStartupChecksComplete
- Loading finish: `FUN_14063b0a0` FinishLoading(loader, a, b, flag) hides the spinner, fades, posts "loadComplete".
  The frame update `FUN_1401f3ad0` calls it when `FUN_1405f73c0(*(0x142ac5140), 6)` and bit 0x10 of loader+0x257e5 is set
  (loader = *(0x142c456c8); args at +0x25814/+0x25818). Also called from `TransitionEventHudFadeIn__vf9` (scripted fade-in).
- **F5 test worked:** setting loader+0x257e5 |= 0x10 on the sp_idle loading screen -> loadComplete -> the world renders
  with the HUD minimap, but there's **no player** (actor handle 0). sp_idle never creates the player.
- Player info ctor/reset = `FUN_140344f30` (sets +0x5ec = 0; called from game init FUN_1401ee680). No static MOV/LEA writer
  of a real handle exists at +0x5ec, so the next step is a runtime HW write-watch during a normal "main" boot (rdmp.ini [debug]).
- Local player: info *(0x1422daf30), +0x5ec actor handle; handle table *(0x142c457f8) 16-byte {obj*, u16 gen}.
- Game object *(0x142c456d0): +0x12e flags (|1 new game, |8 MP load, 0x10 sp_idle mode).

## SANDBOX BOOT: WORKING (2026-11-13) — world + Marston + gameplay camera, no story/NPCs, no input needed
Sequence implemented in src/game/sandbox.cpp (rdmp.ini [boot] root_script=$/content/sp_idle, [sandbox] enabled=1):
1. Root script forced to sp_idle (FUN_1401ee380 replaced).
2. Menus: DLL presses Enter (SendInput scan code) on the title until "enterSinglePlayer" (title -> mode select "Normal").
   Posting the UI events does nothing (they're notifications; the Play flow is ActionScript -> ValidateNormalMode cb).
3. World load starts when FUN_1401ee430 requests the root script (caller 0x1401EE442). After finish_delay_ms (8s),
   the DLL sets loader+0x257e5 |= 0x10 on each Loading* event -> FinishLoading -> "loadComplete".
4. On loadComplete: CreateActor(owner=0x328 (goh[808], static obj 0x1422D9F50 — the story's player owner), "player",
   0, pos, rot, 12) via FUN_1402211a0 -> local player linked (playerInfo+0x5ec = actor handle).
   Owner = an ordinary Layout creates the actor but NOT as the local player.
5. Kill all script threads (scrThread::Kill FUN_1401e6710 on *(0x142b0d1e0)[i] with program != 0) so sp_idle stops
   driving scenic camera shots.
6. Attach the gameplay camera exactly like world-load setup FUN_1401f9830: cam = *(camMgr+0x28);
   FUN_140376e50(cam, playerHandle, 0); FUN_140376f40(cam, 0, 0); cam+0x860 = actor+0x188.
   camMgr = *(0x142c45738); +0x20 = "GameCamera" gohCamera, +0x28 its camera instance (= active camera).
   NEVER deactivate camMgr+0x20 (gohCamera vf2) -> active camera null -> crash reading cam+0x860.
7. Enable player control: controller component = *(actor+0x70); byte +0x48e is a "controls disabled" bitfield
   (spawns as 0xff). Clear like the hogtie-pickup handler: &= 0x82. (putdown sets |= 0x7d.)
Result (verified 00:27): Marston on screen with third-person camera + HUD, WALKS with W, Esc opens the pause menu.
Launch -> playable in ~45-60 s with no input. Open items: legal screen still ~14 s; live player position field
(the actor+0x50->+0x70 etc. values are static spawn copies); spawn location is the story's (736.49, 89.17, 1199.33).
Live player root position: *(actor+0x40)+0x20 (vec3, Y up); also translation in *(actor+0x88)+0x70 / *(actor+0xc8)+0x70
(transform matrices -> heading from the rows before). *(actor+0x50)+0x70 is a static spawn copy. (found with F8 diff)

### Remote-player puppets (verified 00:50): F9 spawns NPCs in front of the player
- Main-thread work: detour on the script VM runner FUN_1402066d0 (runs every frame on the main thread even with no
  scripts; 12-byte position-independent prologue) -> src/game/mainthread.cpp RunOnMainThread().
- Create via the factory FUN_1402209e0(out, owner, name, def, variation, &pos, &rot, 1) DIRECTLY: the wrapper
  FUN_1402211a0 refuses everything while playerInfo+0x5e9 != 0 (it is 1 once the player exists).
- owner = a base Layout (vt 0x141C821C0) from the goh table; NOT goh[808] (that's the player's owner -> "second player").
- def must be a NON-player template: defs = *(0x142b12070), count *(u16*)0x142b12078, def+0x10 = name
  (1344 defs; 0 template_player, 1 template_player_jack, 2 template_player_cs, 3.. template_base_human).
  Player templates crash the player-controller update (FUN_14039fbc0 reads c->+0x10 = null, via FUN_14034a6d0).
- Unique name per actor (we use "rdrmp_remote_N"); variation 12 with def 3 gives a saloon-girl model.

- **playerInfo+0x5ec is NOT stable**: every actor creation overwrites it with the newest actor's handle
  (FUN_140ae3ff0 writes the handle into the controller at actor+0xb8, which is shared). Cache the player's actor
  handle right after the player spawn and use that afterwards (done: g_playerActorHandle).
- *(actor+0x40)+0x20 is NOT per-actor either (showed the last puppet's spawn point). Per-actor translation:
  *(actor+0xc8)+0x70 (and *(actor+0x88)+0x70).

### Puppets: position/heading sync SOLVED via engine teleport (2026-11-13 ~02:15)
- **Actor "is player" flag**: the create-actor wrapper FUN_1402211a0 always calls the factory with last arg = 1
  (= create as THE player; FUN_140264b80 passes goh byte +0xca bit0 as FUN_140ae3ff0's param_6, which writes
  playerInfo+0x5ec / +0x5e9 and grabs the player controller). Puppets must use factory(..., 0):
  CreateActorDirect(..., asPlayer=0). With 0, Marston's own template (def 0 template_player) works as an NPC puppet,
  and the local player keeps control. (asPlayer=1 puppets stole input; the earlier def 0..2 crash was this too.)
- Engine teleport: FUN_140ad4ca0(actorHandle, const Vec3* pos, float headingDeg, 1, 0, 0) (found via
  TransitionEventTeleportWithHeading::vf9 @ 0x1404025a0; actorHandle = *(actor+8) = goh+0xb0). Builds a Y-rotation
  matrix + translation and applies it via FUN_140ad4680 (physics/spatial update). Per-frame calls are fine.
- Heading convention: heading 0 faces -Z; forward = (-sin h, 0, -cos h); read back from transform *(actor+0xc8):
  row0 at +0x40 = (cos h, 0, -sin h) -> h = atan2(-row0.z, row0.x).
- F10 = mirror test (puppets teleported beside the player each frame) works: follow position + heading exactly.
- Player handle is cached right after spawn (g_playerActorHandle); camera/control/position use it.

### Puppet locomotion (walk/run animation): NOT solved (state 02:35)
- AI task route WITHOUT scripts: build the task in a buffer {vt_TASK_GO_TO_COORD 0x141D2C7B8, +8 i32 style,
  +0x10 u8 0, +0x20 Vec3 target}, call FUN_140af93c0(builder{task*,0,0,0}, actorHandle). builder[2] (open
  sequence) must be null. It creates an AI brain on demand (template_player puppets have none) and calls
  FUN_140b385e0(brain+0x1440, task, -1, 0) which memcpy's 0xb0 bytes into the brain's script-task slot.
- Verified live: the brain update FUN_140b111a0 (rcx = core = brain+0x30) runs ~2x/frame per puppet; the slot holds
  our task (vt ok, active=1, pending=1); every start gate in FUN_140b111a0 passes (core+0x155a bit0 && !bit1,
  core+0x155d=1, state byte 0). The go-to task's update (vf13 FUN_140bd4ac0) maps style 1->1, 2/7->2, 3->4, 4->3,
  5->0, then either FUN_140b0ce00 or starts navigation FUN_140b732c0(ctx+0xeb0, req) and polls its status
  (vf 0x18: 1 running, 2 done). Still NO movement for def 0 or def 3 puppets -> suspect navmesh/path request
  failing (rooftop spawn?) or the locomotion layer. ctx (task param_2+0x18) is not core; not resolved yet.
- Debug helpers: F11 follow mode (go-to every 100 ms), LogAiState dumps slot/gate state, ArmExecWatch (DR0 execute
  breakpoint, watch.cpp) to check whether a function runs; WatchExecRcx(i) returns the distinct rcx values seen.
- Runtime checks (02:45-02:56), all via execute breakpoints during F11 follow:
  go-to task update FUN_140bd4ac0 runs every frame (rcx = our task in the slot); it starts a path request
  FUN_140b732c0(nav, req) for each new target (nav object vt 0x141D24DB0, size 0x3b0); the nav object update
  FUN_140b736b0 runs every frame on the main thread (called from 0x140AF8BB5). BUT nav state (+0x350) stays 0
  forever (request counter +0x354 climbs) -> no path is ever computed -> no movement.
  Global nav gate = *(u8*)(*(0x142ad3238) + 0x70) & 1 (disasm TEST [RAX+0x70],1; Ghidra shows "+0xe" because the
  global is typed longlong*) -> it's 1 in the sandbox, so that's NOT the blocker.
  State 0 -> 1 needs the navmesh tile for the actor's position loaded: tile = DAT_142ae0848 tables, state field
  +0x418 must be 3 or 5. Suspect the rooftop spawn has no navmesh / navmesh streaming isn't requested without
  scripts. Next: log that tile state, or test on open ground; or skip pathing (TASK_GO_TO_COORD_* variants,
  FUN_140b0ce00 direct steer at nav+0x120).

### Hands / outfit pieces: FIXED (2026-11-13 06:46)
- Marston and puppets had no hands: right after creating the player the story script calls native FUN_1402826c0(goh,
  bit, 1) for bits 0x1a,0x17,0x19,0x1b,0x1c,0x1d,0x1e (rdrmp/bin/rdrmp_story_trace.log). The native sets that bit in the
  u32 at +0x114 of *(*(*(actor+0x50)+0x88)+0x110) = component visibility mask. sandbox.cpp ApplyStoryComponentMask() sets
  mask |= 0x7e800000 on the player and every puppet -> gloved hands, bandolier, rifle on the back.
- (The old native tracer printed 8-byte VM arg slots as 4-byte values: a[1] was the high dword of slot 0.)
- Model variation (create-actor a7 / factory param_5) = outfit; template_player has 21. ini player_variation /
  puppet_variation (default 12 = the story's; -1 = cycle per F9 for comparing).

### Puppet WALK/RUN ANIMATION: SOLVED (2026-11-13 07:20) via locomotion-desire override
- AI path route is a dead end here: nav requests (FUN_140b732c0 -> nav obj vt 0x141D24DB0) run 0->1->2->0 but return
  result code 6 with 0 points (+0x1fa / +0x2f8) -> no path (no navmesh on the story's rooftop spawn). Off the roof the
  player even freezes (no collision streamed outside the start area: spawn at (696,100,1199) floats, walking plays the
  anim in place). Streaming focus (*(0x142ac50d0)+0xa0, count +0xa8) DOES follow the camera; FUN_1405b3ff0 says loaded.
  -> open issue: collision/navmesh beyond the start rooftop (MP roaming needs it).
- Found with a 3-phase F8 diff (idle / W held / idle) + DR0 write watch on *(actor+0x38)+0xab0: per-actor brain update
  (FUN_140b0ba10, worker threads) -> FUN_140b61910(self, state) -> locomotion FUN_140ba6a80(loco, desire = state+0x240,
  ...), actor = *(loco+0x80). desire = the per-frame movement request (player input or AI), 0x110 bytes, plain data:
  [0x14] local right, [0x15] -0, [0x16] -forward (walk = -1), [0x34] remaining turn (desired - current heading, rad,
  + = left), [0x35] -1, [0x38] desired world heading + pi (rad), [0x3a] -1, [0x3f] 0xc2280000 | moving bit, [0x40] 0x1000.
  It produces *(actor+0x38)+0xab0 = -[0x16], +0xab4 = [0x14].
- core/locomotion.cpp detours FUN_140ba6a80 (prologue 15 bytes PIC, trampoline): captures the local player's desire; for
  registered puppets copies an override desire in before the original runs. Puppets need an AI brain (template_player
  has none): created on demand via FUN_140af93c0 (GiveGoToCoord once).
- IMPORTANT: don't teleport puppets every frame (resets locomotion -> idle slide). Teleport only to correct drift.
- Netcode v2: PlayerState carries the desire sparse (non-zero u32 words, max 20); snapshots split in chunks of 8.
  Receiver: decodes it, re-aims it at a point 0.5 m ahead of the interpolated network position (local move vector from
  the puppet's facing + [0x34] turn + [0x38] heading), applies it; teleports only if error > 2 m (moving) / 0.3 m (idle).
  Verified with rdrmp_bot walking a 4 m circle: puppet walks + turns with real animation, error steady ~0.45 m, no
  corrections. Running/sprint/jump desires not verified yet (needs a real second player).
### Collision / map streaming for the local player: WORKS (2026-11-13 08:00) — earlier "no collision" was wrong
- The off-roof freeze was a bad test: spawning ~20 m above ground freezes a newly created actor (probably no ground
  within the spawn ground-probe). Teleported 3-25 m up he falls and lands normally.
- Probe (rdmp.ini [debug] collision_probe=1: teleport 16 m every 2 s = gallop speed, 6 m above last ground):
  collision followed the player for 1 km of terrain (y 85 -> 118). At x~-271 he landed in a RIVER -> drowned
  (RDR John can't swim) -> death camera moved the streaming focus to garbage (-288,-670,-1023) -> everything
  unloaded. collision_probe=2 walks him into that river (x -257, y 105) to confirm.
- World stream grid: mgr *(0x142ac5098): cell sizes *(mgr+0x20) (64 m), width [0xe] (129 x 101), cells *(mgr+8),
  origin (-6144,-256) .. (2048,6144) (0x1422e42e0/e8/d0/d8), cell loaded = *(u8*)(cell+0xc); ~32 cells (~3-cell
  radius) loaded around the streaming focus. Focus points *(*(0x142ac50d0)+0xa0) (count +0xa8) = the camera.
  FUN_1405b3ff0(*(0x142ac50a0), pos, -, r) = "world loaded around pos"; FUN_140619440 = the grid check.
- TODO: death / respawn handling (drowning, falls) — the sandbox has no story respawn logic.
- Actor::vf31 (0x1402666f0, vtable slot 0xf8) = snap actor to ground (raycast FUN_140898020 up/down by param).

### Remote players stream in/out by distance: WORKS (2026-11-13 08:05)
- Remote puppet object = goh class Actor (vt 0x141C82B90). Actor::vf0 (0x140264ed0) activates (model resources via
  +0xc0, then FUN_140264b80 -> actor instance); Actor::vf2 (0x140265040) deactivates (releases the model/visuals; in
  practice the actor instance pointer survives and its blob shadow stayed -> we also park it 500 m below first).
- netclient: a remote gets an actor within [net] stream_in m (150), released beyond stream_out m (200) or on timeout
  (instead of parking). Re-entering range re-activates the same goh (StreamInPuppet: vf0, teleport to the network
  position, component mask re-applied — vf2 resets it to 0). Verified with stream_in=6/out=8 and the bot circling:
  out/in every lap, model disappears/reappears walking with hands, no crash.
- Not found yet: a real "destroy actor" (FUN_140221770 = change outfit/variation; FUN_140230620 = native that calls
  goh vf 0xf8 + FUN_1402eaa00 deactivate; FUN_1402eaa00 = generic goh deactivate incl. children).
### Direct start: no title / menus / save system (2026-11-13 09:37) — rdmp.ini skip_menus=2
- At UI event "startPadSelected" (boot data load finished; direct_start_event in the ini) the DLL (StartGameDirect):
  posts startScreenExit + mainMenuExit (only trigger the sign-in check), sets DAT_142ac2956 = 1 and calls
  FUN_140637520(loader) (= what the game-flow handler does on "fileStartupChecksComplete": HUD/map init incl. map shader
  "rdr2_map" — without it the minimap's first draw crashes at RDR.exe+0x167315), calls FUN_14063a900(loader) (loading
  screen + load state machines; the ValidateNormalMode callback's core), and sets game(*(0x142c456d0))+0x12e |= 1
  ("new game"). The per-frame level-load trigger FUN_1401f38d0(game) then posts "loadStart" and runs the level load
  FUN_1401f85b0 (-> FUN_1401f8a00 world load -> FUN_1401f9830 world setup -> root script sp_idle).
- Skips the title and mode-select menus and the whole save chain (fileStartPlayerChecks, fileSaveStart/Success,
  fileNewSaveCreated, fileLoad*). Verified: RDR2SAVE0.SAV / RDR2EXTRAS.SAV (%APPDATA%\.1911\Red Dead Redemption\profile)
  untouched across runs; player ready ~37 s after launch (was ~50 s).
- Calling it earlier (fileDoFreeSpaceCheck / setupComplete) or with only FUN_14063a900 doesn't start the load.
- Boot splash (legal pages, Rockstar logo, Double Eleven logo) still plays during the ~20 s boot data load. NOT the
  game's Flash UI: during it only the "Setup"/"Startup" scenes are active and hiding "Setup" changes nothing;
  FUN_1401f9c80 / FUN_1401f9e10 (legal renderer at game+0xd8) patched to ret change nothing either. "EndLegals" comes from
  ActionScript. Likely the Double Eleven layer. Removing it would only show black during the same load.
- UI scene helpers: uiMgr *(0x142aac8b8), root +0xa0, FUN_1400ef100(root, name), vf 0xd8(1) active, vf 0x158 hide.
### Local player death + respawn: WORKS (2026-11-13 09:03)
- Nothing in the engine respawns a dead player in the sandbox (the story script does it normally); no UI event either.
- Health component = *(actor+0x60): +0x20 float health (100 alive -> 0 dead), +0x18 u32 state (2 also while alive on
  slopes / in water -> NOT a death flag), +0x80 damage-type bits (0x2000 drowning?), +0x84/+0x158 time. Player has no
  AI brain (actor+0x28 = 0). Found by an alive/alive/dead/dead state diff of actor + pointees (TakeStateSnap).
- sandbox.cpp DeathMonitor (frame callback): health <= 0 -> wait respawn_delay_ms (ini, 5000) -> release the body
  (StreamOutPuppet: park + goh Actor vf2; this also clears playerInfo+0x5e9/+0x5ec) -> 1.5 s later create a new player
  -> SetupLocalPlayer (cache playerInfo+0x5ec, hands mask, locomotion capture, camera attach + reset, controls).
- The player owner goh[808] never takes another actor after its first player: the factory's object allocation
  FUN_140235cd0 (find-or-create goh by name in the owner; new ones via the type registry *(DAT_142ac2ad0+0x910) key
  0xf) returns null there even after the body is released (traced with 4 execute breakpoints, ArmExecBreakpoints).
  Respawned players are created into an ordinary base Layout with asPlayer=1 -> fully working local player.
- Creating in the same frame as the release "worked" once but the player was invisible; don't.
- A hidden "type anchor" puppet (def 0, parked 500 m under the spawn) is created at boot (EnsureTypeAnchor) - turned out
  not to be the fix, harmless; keep in mind if template unloading ever matters.
- Verified: drown -> respawn on the roof with hands, controllable; twice in a row; no crash.
- TODO: death animation/ragdoll + respawn sync for remote players; respawn points other than the spawn.
### Netcode MVP: WORKING (2026-11-13 02:40)
- shared/net_proto.h: UDP, HELLO/WELCOME/STATE(20 Hz)/SNAPSHOT(20 Hz, all others)/BYE, max 24 players/datagram.
- server/server.cpp -> bin/rdrmp_server.exe [port] [bind ip]; server/bot.cpp -> bin/rdrmp_bot.exe (walks a circle).
- core/netclient.cpp (rdmp.ini [net] enabled/server/port/name/interp_ms): net thread starts once the player exists
  (boot-time Winsock activity killed an early socket); recreates the socket on errors. Main thread per frame
  (mainthread.cpp AddFrameCallback: frame boundary = game clock 0x142314d3c changes; the VM runner is called
  several times per frame) publishes local pos/heading/speed and teleports one puppet per remote player,
  interpolated 100 ms behind. Stale (3 s) remotes are parked 500 m below (no actor-destroy routine found yet).
- Test: rdrmp/tools/run_net.ps1 (server on 127.0.0.1 + bot + game, screenshots, closes all). Verified: bot appears as
  a Marston puppet walking its circle in front of the player.
- TODO: walk/run animation for puppets, actor destroy, nameplates, weapons/aim/fire, horses, 2-PC test.
Gotchas: never __try-probe memory (RDR's VEH crash reporter fires on first-chance AVs -> RDRMessage dialog);
"near" is an empty macro in windows.h; a missing root script is fatal.
Script VM native call site 0x1401E4353 is hooked (natives.cpp): logs/traces native calls (ctx: [0] result*, [8] argc, [0x10] args).

## DIRECTION (2026-11-12): MTA-style sandbox, NOT reviving Rockstar MP
Goal: only the map and players. World events and story/ambient scripts are scrapped. Remote players are fully synced and spawned
in the world by our own code. Game mechanics (run, ride, shoot) come from the engine. Our own netcode (server/client),
like Multi Theft Auto. The native session/join layer below is reference only: it is broken in several places
(joiner handshake stripped, peer-info import `FUN_140457a60` always returns false, socket never opened).

MTA-style RE targets:
1. Injection + per-frame hook: RDR.exe imports DINPUT8.dll, so a dinput8 proxy works (same approach as TDMP). Check whether MTLX.dll anti-tamper reacts.
2. Boot control: root script `$/content/main` (+ `main_z`), loaded by `FUN_1401ee380` (also `FUN_1401ec230` startup).
   Skip it, or run a minimal script, to get "map + player only". Script VM: `scrThread` (`FUN_1401e6710`).
3. Local player: player actor pointer, position/heading/velocity, movement state, current weapon, aim/fire, health.
4. Remote players: create an actor with a player model at a position, then drive it (position/heading interpolation, movement anims,
   aim/fire via the task system: `TASK_SHOOT_*`, `TASK_DRAW_HOLSTER_WEAPON`, ...), plus damage/death sync.
5. Netcode in our DLL (ENet/UDP), server-relayed, with interpolation, MTA-style.

## Build analyzed
- `RDR.exe` (Razor1911-patched copy; build timestamp 2024-11-15). The original `RDR.exe.rzr` has an encrypted `.text` (Rockstar `.rkstr` stub), so only the decrypted copy is readable statically.
- Addresses are for **this build only**. Hooks for a mod must use byte-pattern signatures, not hard-coded addresses.
- Ghidra 11.1.2 + JDK 17. Projects are in `ghidra_proj/` (`rdr_main` = RDR.exe, `rdr_misc` = small binaries).

## Analysis stats
- 50,117 functions after the vtable pass (VtApply created 8,957), 41,132 after the .pdata fix-up (`FixPdata.py` created 3,554 missed functions; 4,043 uncovered entries were chained-unwind fragments, which is expected). 32,402 strings, image base 0x140000000.
- RTTI is stripped (only std/d11 helper classes), so game class names come from strings, not vftables.

## Other binaries (not relevant to MP)
- `d11steamutilities.dll`: Steam achievements only.
- `MTLX.dll`: anti-tamper/integrity module. Leave alone.
- `RDRMessage.exe`: error message box.

## Key finding: the console MP code is still compiled in
Engine layer (RAGE net):
- `netConnectionManager` (FUN_14044c7a0), `[RAGE] netConnectionManager Worker` (FUN_14044c200)
- `netThreadPool` (FUN_14042d590), `snuSocket` / net shutdown (FUN_14042f720)
- Session: `snHostSessionTask`, `snConnectToPeerTask`, `snMigrateSessionTask`, `snAddRemoteGamerTask`, `snEventSession*`, `snMsg*`, `MigrateHostMsg`, `BootPeerMsg`
- rline / presence / QoS: `rlPresenceEvent*`, `rlMsgQosProbeRequest/Response`, `rlDbMsg*`
- `netEvent*` (ConnectionRequested/Established/Closed, FrameReceived, AckReceived, BandwidthExceeded)

Game layer (RDR net objects):
- `NetObjectManager::*Ownership*` events, `NetObjectBase::DataSyncMsg`, `NetObjAckMsg`, `NetObjectCreate/Remove/LocallyDestroyed Event`
- Net object types: `NetGOHActor`, `NetGOHProp`, `NetGOHPickup`, `NetGOHMovable`, `gohNetSessionObject`, `NetArrayHandler`
- Events: `NetActorDeath`, `NetActorEvent`, `NetGameWeather`, `NetPickup::TakePickupEvent`, `SyncData` (FUN_140497f40)
- Game modes/UI: `Posse`, `FreeRoam`, `GAME_LOBBY`, `FREE_ROAM_POSSE_*`, `mp_HUD.swf`, `rdrLobbyLayer`, `NetPlayersList`
- Entry points: `net.StartOnline` (FUN_1401ec230), `net.EnterMultiplayerStartMenu`, `net.inGameSession` / `net.readyForInvite` (FUN_140470ef0), `IsNetGame`

## Transport layer: CONFIRMED stubbed (socket send/recv compiled out)
No winsock imports, strings, or dynamic loads. Tracing the code confirms it:

Init chain (who owns what):
- `FUN_14042eeb0` = main net Init (pair of shutdown `FUN_14042f720`). netMgr+0x40 = socket object, +0xd08 = connection-manager owner.
- `FUN_140444fd0(owner, socket)` allocates cxnMgr (0x860 bytes, ctor `FUN_14044bd10`), calls Init.
- `FUN_14044c200` = `netConnectionManager::Init(this, allocator, ?, socket, ?)`.
  cxnMgr+0x8 = socket*, +0x10 = queue-transport*, +0x18 = allocator (vtbl +0x10 alloc, +0x20 free), +0x20 = pending-send list when no transport.
  Starts thread `FUN_14044bb70` "[RAGE] netConnectionManager Worker".
- Socket object: +0x4 = int handle (<0 = invalid), +0x20 / +0x68 = critical sections, +0x50 = listener list, +0x98 = packet-recorder list, +0xe4 = u16 port.

Worker loop: `FUN_14044bb70` -> every 10 ms `FUN_14044e5d0(cxnMgr, timeGetTime())`, which runs:
- `FUN_14044f2a0` = **receive stage**. Socket branch: the netSocket::Receive call was compiled to `len = *(int*)(sock+4) >> 31` (always 0 or -1), so **nothing is ever received**. Listener/recorder callbacks around it are still there.
  Queue branch (sock==NULL, +0x10 set): `FUN_14046c430` pops `{u64 addr, u8* data, int size, next}` nodes (max 0x400) from a locked list at q+0x18.
  Each received packet goes to `FUN_14044df40(cxnMgr, &addr, buf, len)` = **process incoming packet** (decrypts, dispatches to connections).
- `FUN_14044efe0` = send stage: `FUN_14044da60` packs outgoing frames, then `FUN_140450470(cxnMgr, &addr, buf, len)` = **send**.
  `FUN_140450470` only checks size <= 0x400 and handle >= 0, then returns 0 (success) **without sending anything**. Return codes: 3 = too big, 7 = bad socket, 2 = alloc fail.
- `FUN_14044f660`, `FUN_14044f960`, `FUN_14044bbf0` x16 = connection/channel bookkeeping.

Packet facts:
- Address is 8 bytes (looks like u32 IPv4 + u16 port + pad). Max packet 0x400 (1024) bytes.
- Packets are RC4-encrypted above the transport: `FUN_14046c1d0` (key schedule, 32-byte key) and `FUN_14046c270` (crypt), used by the packer and `FUN_14044df40`. Both peers run the same code, so a transport only moves bytes.

## Socket object: the handle is never set
- Startup: `FUN_140470330` (game net startup) allocates netMgr (0x52248, ctor `FUN_14042e200`), stores it in global **`DAT_142c45620`**, calls RAGE init `FUN_14042eeb0`, then registers channels:
  0 "game session", 1 "party session", 2 "complaint", 5 "voice", 7 "object", 8 "script".
- `FUN_14042eeb0` calls `FUN_140451ef0(netMgr+0x38 socketMgr, netMgr+0x40 socket, 0x67bc)` = **netSocketManager::AddSocket, port 26556**.
  AddSocket writes **handle(+4) = -1** and port(+0xe4) = 26556.
- `FUN_140452170` = netSocket ctor (handle -1), `FUN_140452200` = dtor, `FUN_140451fd0` = RemoveSocket (resets to -1).
- No code in the socket manager writes a valid handle (no socket()/bind() equivalent exists). The handle stays -1, so:
  receive length = `-1 >> 31` = -1 (nothing), and send `FUN_140450470` returns **7 (bad socket)** before reaching the stub.
  -> The send hook must **replace FUN_140450470 entirely**, and the receive hook must replace `FUN_14044f2a0`.
- netSocket layout: +0x4 handle, +0x8 owner mgr, +0x20/+0x68/+0xb0 critical sections, +0x50 listeners, +0x98 recorders, +0xe4 u16 port, +0xe6 flags.

## Session layer (names recovered from GetName getters)
- `VtApply.py` named 671 classes through their `lea rax,[name]; ret` getters (`GetName_*`, `vt_*`, `*__vfN`). Task vtable: vf0 dtor, vf1 GetName, vf3 Start, vf4 Update(dt), vf7 Finish(result).
- Task classes: `snHostSessionTask`, `snHostStartTask`, `snQueryHostConfigTask`, `snQueryConfigTask`, `snGuestRegisterForMatchTask`, `snGuestStartTask`, `snHandleJoinRequestTask`, `snAddRemoteGamerTask`, `snConnectToPeerTask`, `snJoinGamersToRlineTask`, `snLeaveGamersFromRlineTask`, `snDropGamersTask`, `snMigrateSessionTask`, `snChangeAttributesTask`, `snSetInvitableTask`, `snRegisterRemoteGamersForMatchTask`, `snEndTask`, `snDestroyTask`.
- `FUN_1404418f0` = **snSession incoming-message dispatcher** `(session, ?, ?, envelope*)`. The envelope starts with the 16-byte sender address; +0x18 = payload ptr, +0x20 = payload size. Each branch deserializes one snMsg (`FUN_14043a290`, `FUN_14043aa70`, ...).
- Adding a remote player: dispatcher -> alloc 0x450 -> `FUN_140460120` (ctor; **snConnectToPeerTask is embedded at +0x330**) -> `FUN_140460430` configure -> `FUN_140442690` (session AddRemoteGamer) + `snJoinGamersToRlineTask`.
- `FUN_14044cce0(cxnMgr, ..., request*, status*)` = **peer-address resolve request**, queued in the list at cxnMgr+0x7a8. Connect-task fields: +0xc0 request, +0xc4 resolved addr (u32 ip, u16 port), +0x10c status.
- `snConnectToPeerTask__vf4` (Update) branches on status:
  3 = use the resolved address; 1 = pending, wait; else = **make up `127.0.0.16+n : 0xFFFF`** (`0x7f000010 | counter`).
  Then `FUN_14044ce50` = **cxnMgr::OpenConnection(addr, channel<16)** -> connection id.
- Nothing found that completes the resolve requests on PC (the console used XNet/NP signaling), so peers most likely end up on fake 127.x addresses.
- Joiner side: `snQueryHostConfigTask__vf4` sends the config request (up to 10 tries) via `FUN_1404350b0(DAT_1422de544, msg)`. **Still open:** where the host's address comes from in the first place (rline session info / matchmaking / invite).

## Join flow: the host half survives, the joiner half was stripped
Message descriptors live in .data around 0x1422de380-0x1422de840: `+0x0` base, `+0xc` **u32 message id**, `+0x18` name ptr.
Writing a header = `FUN_1404350b0(id, bitbuf)`; reading = `FUN_140431870` then compare with the id.
Code references per message id (cmp = receive/deserialize, load = send/serialize):

| message | id addr | receive | send |
|---|---|---|---|
| rlMsgSearchRequest | 1422de384 | - | `FUN_1404564d0` (serializer, called by rline pump `FUN_140456bb0`) |
| rlMsgSearchResponse | 1422de3bc | `FUN_140456bb0` | - |
| snMsgConfigRequest | 1422de544 | dispatcher `FUN_1404418f0` | `snQueryHostConfigTask__vf4` (**builds it, never sends, then Finish(failed)**) |
| snMsgConfigResponse | 1422de57c | `FUN_14045f130` | (not found by id) |
| snMsgJoinRequest | 1422de5b4 | `FUN_140439740` deserialize, `FUN_140441460` host handler | **none: joiner send path removed** |
| snMsgJoinResponse | 1422de5ec | **none: joiner receive path removed** | `FUN_140439b30` serialize, `FUN_14043ef90` host send |
| snMsgAddGamerToSessionCmd | 1422de624 | `FUN_14043a290` -> dispatcher -> snAddRemoteGamerTask | `FUN_14043a070` |
| snMsgStartMatchCmd | 1422de6cc | dispatcher (-> snGuestStartTask) | `FUN_14045e3f0` |
| snMsgRegisterForMatchRequest/Response | 1422de694 / 1422de50c | yes | yes |
| snMsgRequestGamerInfo / SessionMemberIds | 1422de81c / 1422de7e4 | yes | yes |

- Session entry points: `FUN_14043d090` -> `FUN_140442e80` = **snSession::Host** (creates snHostSessionTask; called from `FUN_14044a160`, `FUN_1404f86b0`, `FUN_1404cda80`).
  `FUN_140443010` = HostStart. `FUN_14043eaf0` = host creates snHandleJoinRequestTask.
  `FUN_14043d940` = snSession::QueryConfig on the global session **`DAT_142b54a50`** (driven by netMgr update `FUN_140430f00`).
- No `snJoin*Task` class exists. The joiner's join handshake (send JoinRequest, handle JoinResponse) was dead-stripped,
  and the host-config query is gutted (always fails). Everything **after** joining exists on both sides
  (AddGamerToSession, StartMatch, RegisterForMatch, member ids, gamer info, object sync).
- So the mod must **re-implement the joiner's handshake**: build snMsgJoinRequest in the same bit layout the host's
  deserializer `FUN_140439740` reads, send it to the host's virtual address, parse the host's JoinResponse
  (layout = serializer `FUN_140439b30`), and put the guest session into the joined state the original join task would have.
  Next RE step: get the exact field order from `FUN_140439740` / `FUN_140439b30` and find the session state fields
  (session+0xca8 state, session+0x195 role) that the guest path in the dispatcher checks.
- **Host side is broken too:** JoinRequest field 2 is read by `FUN_140457a60` (peer-info import), which peeks up to 88 bytes,
  stores the first u64 at +0x10, and **always returns false** (verified in the disassembly: every path runs `XOR AL,AL` before the only RET).
  It's also called by the AddGamerToSessionCmd reader `FUN_14043a290`, so both deserializers always fail.
  JoinRequest layout: u64 token(!=0) | peerInfo blob(<=88B) | 2b | 10b len(<=0x200) | len bytes | 1b | 1b.
  JoinResponse layout: u64 | 2b result | 3b | 10b lenA | 10b lenB | A bytes | B bytes.
- rline search: `FUN_140456bb0` (pump; called from `FUN_140453d70`, `FUN_1404546e0`) still sends search requests and handles responses (magic `0x8ae45` in the request).
  It could serve as LAN-style discovery, but whether it actually reaches the network is unverified.

## Plan for our transport (proxy DLL / ASI)
1. Hook `FUN_140450470` (send) -> forward (addr, buf, len) over our own UDP/ENet/Steam socket; return 0.
2. Hook `FUN_14044f2a0` (receive stage), or let it run, and feed packets by calling `FUN_14044df40(cxnMgr, &addr, buf, len)` from the worker thread.
3. Map RAGE 8-byte addresses <-> real peers (a virtual-IP table in our layer).
   Best place: hook `FUN_14044cce0` (resolve) and complete it right away with status 3 and **our** virtual address for that peer,
   so the game never falls back to the anonymous 127.0.0.16+n addresses (which carry no peer identity).
4. Joining: there is no Join to feed a host address into. The joiner handshake must be re-implemented (see "Join flow").
   Our launcher/server supplies the host's virtual address; our DLL sends JoinRequest, handles JoinResponse,
   and moves the guest session to "joined". After that the game's own AddGamer/StartMatch messages take over.

## Tools
- `ghidra_scripts/ExportInfo.py`: function/string/import/RTTI exports -> `ghidra_out/<bin>/`
- `ghidra_scripts/DecompileList.py <out.c> <addr...>`: decompile chosen functions, plus a .pdata coverage report
- `tools/RipScan.ps1`: find RIP-relative code refs to addresses (finds tiny leaf getters Ghidra never disassembled)
- `tools/VtScan.ps1` -> `ghidra_out/RDR.exe/vtables.tsv`: all 6,869 MSVC vtables (COL + code pointers)
- `ghidra_scripts/VtApply.py`: creates vtable slot functions and names classes from getters
- `ghidra_scripts/DecompByName.py <out.c> @<regex-file> [max]`: decompile by name regex (pass the regex in a file; cmd mangles | and ())
- `ghidra_scripts/RefsTo.py`, `FindPtrs.py`: refs to addresses / raw pointer search
- `ghidra_scripts/FixPdata.py`: creates functions from .pdata entries Ghidra missed
- `ghidra_scripts/Callers.py <out.c> <0|1> <addr...>`: callers of each target (+ decompile them)
- `ghidra_scripts/CalleeTree.py <out.c> <depth> <max> <addr...>`: decompile a call tree
- Run on the saved project: `analyzeHeadless ghidra_proj rdr_main -process RDR.exe -noanalysis -readOnly -scriptPath ghidra_scripts -postScript <script> <args>`. Only one process can open the project at a time.
- `decomp/net_core.c`: first decompile batch of the net functions above
- `decomp/cxnmgr_worker_tree.c`, `decomp/socket_io_tree.c`, `decomp/send_tree.c`, `decomp/*_callers.c`: transport trace

## Boot splash / loading screen / engine fade (2026-11-13 ~11:45) — core/bootvideo.cpp + sandbox.cpp
- Boot render FUN_1405f4390 clears black, then (legals controller *(0x142AC5130), countdown +8 > 1000) calls
  FUN_1405f4cc0 = draw legal pages (Flash) + Rockstar logo Bink. **skip_legals=1 NOPs that call (0x1405F44F2)**; the
  legals LOGIC still runs (EndLegals posted, platform sign-in finishes behind it). Skipping the logic instead
  (countdown=4, ctrl+0x11 done, uiMgr+0x78) outruns the sign-in -> "You have been logged out of Rockstar Games" box.
  Game's own skip: FUN_1406558e0/FUN_1403303d0. Main update FUN_1401f5820 continues when (ctrl==0||ctrl+0x11) && uiMgr+0x78.
- Logo video: one in-memory Bink (logo_hires/lowres, loaded in ctor FUN_1405f4690 unless *(u8*)0x142B67D80) opened in
  FUN_1405f5070 after "LegalsCompleted". BinkOpen returning null STALLS the boot (player flag +0x79 never clears).
  **skip_videos=1: BinkOpen IAT hook sets FrameNum(+0xc)=Frames(+8)** -> FUN_140752740 ends it -> normal path.
- Loader UI movie wrappers (Scaleform, draw = vtable slot +0x28 FUN_1401157d0, advance +0x18; name at +0x68):
  "loading" vt 0x141CE4118 (LoadingScreen art + revolver), "startscreen" vt 0x141CE5318 (title logo), "fader"
  vt 0x141CE3C18 (loader+0xc418), "popup" vt 0x141CE3B18. **hide_loading_screen / hide_title_screen stub slot +0x28**
  (logic keeps running: Loading* events, loadComplete). Hiding the LoadingScreen/LoadingSpinner SCENES kills the
  Loading* events -> finish never happens.
- Engine fade: FadeOut FUN_14063b1b0(loader, sec, alpha, flag) (pushes "FadeToBlack" scene), FadeIn FUN_14063b0a0
  (pops it, posts loadComplete; frame update calls it on finish with loader+0x25814 sec / +0x25818 alpha).
  Fader state: +0x257e5 bit8 active, +0x257ec bit1 to-black, +0x25800 value, +0x25804 alpha, +0x25808 speed (1/sec),
  colour via FUN_14063b3c0(loader, float rgba[4]). The fader is NOT drawn while the loading scenes are up (not in the
  loading render list) -> sandbox does FadeOut(0) at player spawn, waits fade_hold_ms (camera settles; otherwise a
  scripted-camera brick wall / desert flashes), then FadeIn(fade_in_ms). Verified smooth 1.5 s fade.
- The "black" while loading measures #1C1819 in screenshots, identical to the engine fader's full black -> it is the
  game's black after its brightness/gamma, not a leftover layer. Debug aids: [debug] ui_draw_log (detour on
  FUN_1401157d0 via DetourPic), fader_log, fade_color_test (red fader), hide_scene.

## Own game loop / boot (rdmp.ini [game] own_loop=1) — core/gameflow.cpp (2026-11-13 ~13:15, WORKING)
Engine structure: main FUN_14007f860 -> app FUN_1401fd270 (vt 0x141C7B008; +8 = create game + Game::Init, +0x18 = tail
jump to Game::Run). Game object vt 0x141C7AFD0: +8 Init FUN_1401ee680, +0x10 Run FUN_1401f3140 (frame loop),
+0x28 Update FUN_1401f5820. Render thread FUN_1405d9780: rm(*0x142AC50D0)+0x34 = loading mode -> FUN_1405f4390 loop
(boot/loading frame: legals controller, Bink loading movies rm+0x6e8, loading UI), else FUN_1405c8720 normal render.
Run starts the front-end script "$/content/PressStart" (thread id at game+0x144) before its loop.
What own_loop installs (all verified to boot, player ready ~16 s, no crash):
- OurRun (game vt +0x10) = transliteration of FUN_1401f3140 minus PressStart, plus BootStep. NOTE FUN_1400B70D0 takes a
  persistent frame-time slot (Run passes the same stack slot each frame) - keep it outside the loop.
- Init: JMP 0x1401EF9D7 -> 0x1401EFA21 skips the legals/logo controller (keep FUN_14011a220 UI renderer init before it!).
- OurLoadingFrame replaces FUN_1405f4390: frame begin (*0x142AC50C8 vf20), streamer bookkeeping (ac4c98 CS, FUN_14053ab10,
  FUN_140517a50), FUN_140ebf550, black clear, UI ADVANCE ONLY (ui+0x1e0=1; FUN_140119f10(ui) - movies (HUD, fader) load
  inside their Advance), present (vf28).
- Loading ("loading" vt 0x141CE4118) + title ("startscreen" vt 0x141CE5318) wrappers: Advance/Draw stubbed.
- BootStep: wait game signed-in check FUN_140ef0e70(*0x142AAC8D8) (what the legals' 7 s hid; else "logged out" box,
  shown by FUN_140330a60) -> uiMgr+0x78=1 (boot gate) -> BeginWorldLoad: 0x142AC2956=1, close "Startup" scene,
  post startScreenExit/mainMenuExit, FUN_140637520 (HUD map init + UI movie load requests), game+0x12e|=1 -> hold
  loader fader black (+0x25800=1, ec|=1, e5&=~0x48) until FUN_1401f38d0 runs the level load -> drop top UI phase
  "effects" (the loading screen cleanup normally pops it; it covers all UI) -> stream_ms -> RequestFinishLoading ->
  loader+0x257c0=1 (HUD draw switch, cleared by the level load; front end sets it via native 0x140655680).
- WORLD STREAMING START (the key fix): FUN_1401f3ad0 does a one-time step when the title screen ("StartScreen1") shows:
  if (*(0x142AC5140)+0x124) { +0x124=0; DAT_1422A3E2C=1; grid(*0x142AC5098)+0x28=0; sc+0x70=(100.0f,0);
  sc+0x78=0; sc+0x7c=10.0f; sc+0x11f=0 }. Without it the world grid never streams (0 cells loaded) -> no collision,
  the player stays a dormant low-LOD shell (no hat, can't walk, turning only), no minimap. BeginWorldLoad does it.
- Result (verified 13:12): launch -> player in world ~16 s, engine black throughout, engine fade-in, HUD + minimap,
  full-LOD Marston with hat, walks; netcode puppets work. Remaining cosmetic: one ~0.1 s flat dark-brown frame at the
  loading->normal render hand-off. Debug aids: [debug] scene_report (state dump at spawn+2/6 s: game state, input
  pads, desire, stream grid, UI list), input_trace, ui_draw_log, signin_log; [game] replace_loading_frame=0.
- Bisect lesson: compare live state dumps between own_loop=0/1 (scene_report) instead of guessing; the grid line
  ("N loaded") found it.

## Spawn point = story start (2026-11-13 ~14:05)
- Story boot (tools/run_story.ps1: root script main, sandbox spawn off, [debug] pos_log=1): main creates the player at the
  placeholder rooftop (736.49, 89.17, 1199.33), plays the intro (Morningstar ferry at Blackwater, cameras around
  (858, 80, 1245)), then places John at (-2208.91, 16.51, 2605.41) heading -100.3 = Armadillo Station (train arrival).
  After that the story loops loadStart/loadComplete (also with the engine flow) - not needed for the sandbox.
- rdmp.ini spawn_x/y/z/heading now = Armadillo Station; respawn uses the same point.
- gameflow: after our boot, later "loadStart"s are finished by us after stream_ms (no loading screen to end them).

## Radar map + pause map: WORKING (2026-11-17 ~21:40) — core/gameflow.cpp BootStep HUD-on step
Root causes were script state our boot never sets (no story script runs), not missing textures or render bugs.
- **Radar zoom.** The radar draws its world-map tiles (`streaming_worldMap_N`, 12x12 grid of 500 map units, one DXT1
  596x596 texture each) through an ortho camera in FUN_140692340, with ortho half-size = radar+0xc (0.8371) *
  max(zoom / 0.75, 1) * 0.5, centred on (player + radar+0x18/+0x1c) * 0.8371.
  - zoom = entry+0x2a0 of the HUD entry list loader+0x25760 (+8 entries, stride 0x350, +0x10 u16 count, 5 entries).
    It is the radar diameter in metres (the blip code compares distances against zoom/2).
  - Constructor default 1.2: the radar shows ~1 texel, which looks blank/transparent.
  - Scripts set entry+0x2a8 via native 0x140654430; the HUD reset FUN_1406399e0 copies +0x2a8 -> +0x2a0.
  - Fix: SetRadarZoom writes +0x2a8 and +0x2a0 on all entries; rdmp.ini [sandbox] radar_zoom=150.
- **Radar flags.** These are still needed: DAT_14227D32E (tile streaming) and DAT_14227D32F (map draw).
  - The earlier projection globals (bee918..) and the mapRenderProxy show did not matter; both were removed.
- **Pause map.** It opens fine: open flag 0x142AC50BB, `worldMap_LOD_NN` txd loads.
  - The draw FUN_140600f20 also needs 0x142AC5257 <- 52AA. FUN_140603410 sets that only when the map tiles around the
    centre are in AND the UI texture dictionary "blips" is loaded.
  - "blips" is requested by scripts through FUN_1400fba10(*0x142C45608, name): request UI txd, list +0xf8 entries
    stride 0x60, +0x6f8 count.
  - Fix: request "blips" at HUD-on. The full map then shows the whole world with the player marker.
- **How it was found.**
  - [debug] radar_trace=1: detour on the tile draw FUN_140690ef0 logs draws/tile range/live zoom.
  - [debug] map_trace=1: pause-map gates + "blips" state.
  - The radar's blend is state 2 = mode 4 (src * destAlpha + dest, mask written with color-write 8). It is not broken:
    the map is a translucent overlay by design.
  - The game renders through D3D12 (Double Eleven "d11" layer). The state setter is FUN_140147110(id, value), which
    stores into (&0x142AC0B60)[id].
- Script notes: the radar effect `rdr2_map` (techniques drawMask/drawMap/drawRadar/drawPath, vars DiffuseTex, MaskTex,
  NormalTex, light vars, g_fAspect, g_fMaskAnim) is set up in FUN_14068aba0.

## Pause menu without freezing the world (2026-11-17 ~22:40) — rdmp.ini [sandbox] no_pause_freeze=1 (default)
- **How pausing works.**
  - The pause menu calls FUN_140331580(uiObj *0x142AC4748), which bumps the pause counter +0x3df and requests game
    state 4 (next 0x1422D9C0C, change flag 0x1422D9C08).
  - Closing it calls FUN_1403315b0, which decrements the counter and requests state 3 when it reaches 0 and
    PauseMenuScene is gone.
  - Game::Run applies the state to 0x1422D9BD0: 3 = play, 4 = paused, 5 = loading/fade, 6 = exit.
- **The freeze is an MP rule.** Every "paused?" test is
  `state == 4 && (!*(net 0x142C456B8 + 0x1634) || DAT_142B0EBC8)`. In a net session the world keeps simulating in
  state 4.
  - These tests are in Game::Update (world sim, 12 sites), FUN_1405c5220 (game clock 0x142314D3C) and the renderer.
  - net+0x1634 is read in about 170 places (actor/prop/pickup vf40, UI), so it must not be set globally.
- **Fix (gameflow.cpp).**
  - OurRun presents state 3 only around the Game::Update and FUN_1405c5220 calls when state is 4, then restores 4.
    The UI and menu logic and the unpause path keep seeing "paused".
  - Three render-thread tests are patched JNZ -> JMP so they take "not paused": 0x1405C8A46, 0x1405CBD8E, 0x1405CC44F.
  - Verified: the game clock advances in real time behind the menu, the menu opens and closes with Esc, the world is
    drawn live behind the menu (watch, camera), and remote players keep moving (user-confirmed).
  - Debug: [debug] pause_trace=1. Test with tools/run_pause.ps1 -NoFreeze 0|1.

## Server layer on the MafiaHub Framework (2026-11-19)
- Framework: C:\Users\ELITE\MafiaFW\Framework-develop (MafiaHub Framework v10.5.1, zip of develop). Verified unmodified:
  all 5.7k framework files keep the archive timestamp 2026-07-21 23:30:24; the 6 newer files are the MafiaHub Services
  package + its cache, which the framework's own CMake downloads. Not used: Desktop\Framework (Soapbosnia fork, modified).
- Our project: code/projects/RDRMP (auto-discovered; the framework is not edited). See its README.txt.
  RDRMPServer (FrameworkServer) + RDRMPClient (headless FrameworkClient: \bot / \bridge). Build: code\projects\RDRMP\build.bat.
- Entity RDRMP::Player = net_proto v2 PlayerState + health + nickname. Y-up -> interest grid XZ (framework default).
- Bridge: rdmp.dll unchanged; it talks the old UDP protocol to 127.0.0.1:27020, the bridge is its framework client
  (WELCOME id 0xFFFF; remote ids = framework net ids). Test: rdrmp\tools\run_fw.ps1 -> bot1 puppet walks in front of the player.
- Gotchas: GitHub is blocked on this PC (TLS handshake fails; jsDelivr works). A configure with a changed FetchContent
  state deletes build/_deps/v8pp-src before re-cloning -> v8pp now from C:\Users\ELITE\MafiaFW\deps\v8pp-2bada50
  (-DFETCHCONTENT_SOURCE_DIR_V8PP). Server bound to 0.0.0.0 raises a Windows Firewall prompt; tests use --host 127.0.0.1.
- 2026-11-19 ~17:50: NATIVE in-game framework client works. rdrmp_fw.dll (code/projects/RDRMP/client_dll, FrameworkClient headless,
  /MD) is loaded by rdmp.dll's net thread (LoadLibraryEx + LOAD_WITH_ALTERED_SEARCH_PATH from [net] fw_dir so libnode/libcef
  resolve), C table rdrmp/shared/fw_api.h. rdmp.ini [net] backend=framework|udp. Health (*(actor+0x60)+0x20) is sent; server
  'tp' -> ForceState -> fw poll_forced -> TeleportLocalPlayer on the main thread (verified). Framework logs -> bin\fwlogs + rdrmp.log.
  Quirks: server drops the first stdin line; framework ignores --apihost/--apiport (our main.cpp applies them).
- 2026-11-19 ~17:58: two game copies on one PC FAIL at the platform layer: the second RDR.exe (RDMP.exe --instance 2) exits ~1 s
  after start (our DLL had just loaded; the game's own boot never ran), and the first copy shows "You have been logged out of Rockstar
  Games". Rockstar sign-in = the crack's platform layer -> not analysed/bypassed (project rule). Two players need a second PC or a VM.
  Kept: RDMP.exe --instance N / --name X (rdrmp_N.log, name+N, spawn 5 m ahead facing player 1), shot.ps1 -ProcessId/-Front,
  tools/run_two.ps1. RDRMPServer now binds 127.0.0.1 by default (--host/--apihost 0.0.0.0 for LAN).
- 2026-11-19 ~18:06: the user saw "logged out of Rockstar Games" + black screen with ONE copy. Cause: started via PlayRDR.exe/RDR.exe
  (no rdmp.dll; rdrmp.log untouched). RDMP.exe launches fine (verified twice). Added: RDMP.exe starts the local RDRMPServer.exe
  (own console) when [net] start_local_server=1, backend=framework, server=127.0.0.1 and none runs; desktop shortcut
  "RDR Multiplayer.lnk" -> rdrmp\bin\RDMP.exe. Verified: shortcut -> server + sandbox + connected in 26 s.
- 2026-11-19 ~18:13: TWO COPIES ON ONE PC WORK (SDMP-style). RE: the game's main FUN_14007f800 calls FUN_140eb8e40 =
  CreateMutexA("esdksfkfhkhdfj2255984x") and returns 1 when GetLastError()==ERROR_ALREADY_EXISTS (game code, .text). core/instancediag.cpp
  IAT-hooks CreateMutexA and clears ALREADY_EXISTS for that name when InstanceId()>1 (RDMP.exe --instance N). The earlier
  "logged out of Rockstar Games" on copy 1 was a side effect of copy 2 exiting through that guard; with the guard passed both
  copies sign in and play (verified: both in world, both connected, each sees the other as a puppet, no warning).
  Shortcuts: Desktop "RDR Multiplayer" (copy 1 + local server), "RDR Multiplayer (2nd copy)" (--instance 2). Test: tools/run_two.ps1.
- 2026-11-19 ~18:40: the random "logged out of Rockstar Games" box with ONE copy (via RDMP.exe) = boot race. RE: UI alert update
  FUN_140330a60 (per frame in Game::Update) tail: if !FUN_140ef0e70(*0x142AAC8D8) && (legals ctrl *0x142AC5130 == 0 || ctrl+0xd)
  && StartScreen1/2 not active (vf+0xd8) && uiMgr(*0x142AAC8B8)+0x7c == 0 -> show "SocialClubReturnToMenu" once (+0x3e9 latch);
  OK -> AwaitRebootTransition -> legals (black screen). Real boot: legal pages cover the first ~7 s. Ours has no legals ctrl, so
  the check ran from frame 1 and sometimes beat the sign-in (which only progresses inside the game loop - a pre-loop wait just
  times out) by 4-12 ms. Fix (gameflow.cpp UiAlertUpdateHook, DetourPic 14-byte prologue): skip FUN_140330a60 while boot phase 0
  && !SignedIn() (max 20 s); after sign-in it runs every frame unchanged. Verified: race run (controllerDisconnected 5 ms before
  sign-in) no box; 3 more launches clean.
- Gotcha: the game's NVIDIA DLSS module spawns ~15 nvngx_update.exe per launch; they outlive the game and inherited our log handle
  (rdrmp.log locked -> rdrmp_pid*.log fallback). log.cpp now opens with "wN" (non-inheritable). Also: relaunching while the old
  RDR.exe is still exiting hits the game's own single-instance mutex (new copy exits with 1) - wait for the old process to exit.
- 2026-11-19 ~19:20: copy 2 crashed on its first puppet spawn: FindLayoutHandle (goh scan) read an object's vtable right after
  IsReadable() said OK (race with the streaming threads freeing objects right after world load). Fix: TryRead64 via
  ReadProcessMemory(self) - NOT SEH: the game's crash reporting reacts to first-chance AVs and starts RDRMessage.exe even when the
  fault is handled. Verified 2 rounds x 2 copies via the desktop shortcuts: both in world, connected, see each other, no box, no crash.

## Exact position/movement sync (2026-11-20)
- Measurement: [debug] net_trace=1 -> rdrmp_trace[_N].csv (QPC clock shared by game copies on one PC): L rows = own player
  (+ raw desire words), R rows = each remote's network target, puppet pose, error. tools/run_sync.ps1 (2 copies, scripted
  route on copy 1 via tools/key.ps1 -ProcessId/-Scans with Alt-tap focus; copy 2 topmost for screenshot bursts) +
  tools/sync_report.ps1 (error vs truth at the same instant / minus best-fit latency, heading, teleports).
- Desire word 0x3f low byte = gait: 0 stand, 1 walk, 4 sprint (old code read only bit 0 -> sprint looked like standing ->
  snapped every frame). "Moving" now = interpolated velocity > 0.3 m/s (gait bits stay set while walking into a wall).
- Teleport RE: FUN_140ad4ca0 -> FUN_140ad4680(entity, mtx, 1, p4, p5, p6). Both p4 branches reset the motion component
  *(actor+0x38) (p4=1: FUN_140ce4190 resets 23 sub-objects; p4=0: FUN_140cf01f0 + FUN_140cfb6e0 reinit) = why teleports
  stop the walk anim. The move itself = message 7 to FUN_140ae0100(entity, msg): +0x10 old rows, +0x50 new matrix*,
  +0x58 flags (0x6b; bit0 = reset motion fields + FUN_140cf8310, bit2 = skip cloth re-init, bit6 = physics move
  FUN_14089dc60, bit7 = camera snap), +0x59 bit0 = update AI position. sandbox.cpp NudgePuppet sends it directly with
  flags 0x6e -> position + facing move while the locomotion keeps animating (verified by screenshot bursts: full stride).
- Controller (netclient.cpp): remote desire drives the animation (gait kept; steered by pure pursuit 0.35 s ahead on the
  remote's path; stops instead of turning back); every frame NudgePuppet pulls the puppet (tau 0.1 s) to the target
  predicted 0.1 s + lead_ms ahead along its velocity, facing eased to the remote heading; teleport only > 1.5 m moving /
  > 1 m standing; standing: walk in / tiny snap after 0.4 s / turn in place. QPC sample timestamps, interp_ms 50.
- Result (same instant, copy 1 vs copy 2): moving mean 0.60 m -> 0.06 m (p95 1.12 -> 0.11), lag 200 -> 25 ms, heading
  13 -> 4.4 deg mean, standing p95 4-5 cm, teleports 41 -> 1 (spawn). Network target alone: 125 ms behind, 1-2 cm accurate.

## Network delay cut: 125 ms -> 40 ms (2026-11-20)
Measured with send timestamps (one PC = one QPC clock, so arrival - send = the real delay; trace R cols 15-17 =
transit, clock offset, lead; sync_report prints TRANSIT/OFFSET/LEAD). Where the old ~125 ms went and the fixes:
- interp buffer 50 ms timed by ARRIVAL (jittery) -> PlayerState.timeMs (protocol v3, fw API v2, Player entity field) =
  sender's game-frame capture time; receiver maps sender clock -> local with min(arrival - send) over 3 s (eased), so
  the timeline is jitter-free and the buffer is now interp_ms=30. Past the newest sample: extrapolate <= 100 ms.
- rdmp.dll net thread slept 16 ms (and 15.6 ms timer resolution) -> woken by an event from every game frame + 4 ms
  wait with timeBeginPeriod(1).
- rdrmp_fw.dll wrote the local state AFTER Instance::Update -> every state waited one more call. Now written before.
- ReplicaManager3 default priority High waits for MafiaNet's update thread (WaitOnEvent(10)) -> SetDefaultPacketPriority
  (Immediate) on client (OnConnectionFinalized) and server (PostInit); ReplicationManager is a public RM3 subclass,
  so this needs no framework change.
- Server sleep_for(1 ms) between ticks oversleeps at the default timer resolution -> timeBeginPeriod(1) in server main.
- Server forwards an update only on the tick AFTER it arrives (RM3 serializes before applying that tick's packets):
  60 Hz -> mean transit 33 ms; server default now 120 Hz (main.cpp; --tickrate N / rdmp.ini [net] server_tick_hz,
  the launcher passes it) -> mean 19 ms, fastest 11 ms. Clients serialize at the server tick (handshake tickRate).
- lead_ms=auto (default): interp_ms + (max(myPing-10,0) + max(theirPing-10,0))/2 + tick + 2. MafiaNet's ping reads
  ~10 ms on localhost (thread wakeups), hence -10. Each player's ping rides in the Player entity (pingMs).
- Stuck snap: gap > 0.3 m not shrinking for 150 ms while the remote moves -> teleport. Puppets (NPCs) hit an NPC-only
  blocker at x ~ -2202.4, z 2610-2611 near the Armadillo spawn that the player walks through.
Result (run_sync defaults): network target 125 -> 40 ms old; puppet 0 ms behind (was 25), moving mean 0.057 -> 0.045 m,
median 0.049 -> 0.018 m (walking 1-2 cm, sprint/curves 7-10 cm), p95 0.11 -> 0.19 m (blocker moment + first steps).

## Native registry + blips (2026-11-21)

- Natives register at static init: `lea r8,[handler]; mov edx,<joaat(lowercase name)>; call 0x1401E7140`, 3439 of
  them. The registrar inserts into an open-addressed table: entries `*(0x142B0D210)` (16 bytes: u32 hash, u64
  handler), capacity `*(u32*)0x142B0D218`, count `*(u32*)0x142B0D220`, slot `hash % cap`, step `(hash>>1)+1`.
  Table dump: `natives_0x673783F3.csv` (`tools/extract_natives.py`). Names: RDR-PC-Natives-DB (K3rhos, MIT).
- Native context: `+0 result*, +8 argc, +0x10 args* (8-byte slots), +0x18 vector count, +0x20 vector refs,
  +0x40 16-byte vector copies`. The old probes used 4-byte slots (results about specific natives invalid).
- Blips: `ADD_BLIP_FOR_COORD 0xC6F43D0E -> 0x140653B90` (Vector3*, icon, min distance, bool, int); pool at
  `loader+0x2270`, 199 slots; needs the HUD entry list up. Full table and engine notes: docs/SCRIPTING_RE.md
  "Native registry" / "Blips". Implementation: core/scriptnatives.cpp, core/blips.cpp.


## Player input path + MTA-style context switch (2026-11-21)
MTA:SA (studied from mtasa-blue, GPLv3 - only the method is used): remote players are real `CPlayerPed`s; a hook on
`CPlayerPed::ProcessControl` copies the remote's synced `CControllerState` into the single global pad (plus camera
rotation, gravity, stats), runs the game's own player code, then restores the local pad (`SwitchContext` /
`ReturnContextToLocalPlayer`, multiplayer_sa/multiplayer_keysync.cpp). Puresync packet (CNetAPI::ReadPlayerPuresync):
keys, position, rotation, velocity, camera rotation, flags. Receiver: SetMoveSpeed(velocity), SetControllerState,
SetTargetPosition = the error (target - current) is applied linearly over the next sync interval
(CClientPed::UpdateTargetPosition), warp only beyond 5 + 5 * speed.

RDR (build 0x673783F3), found with write watches (jump_probe=3/5) + Ghidra:
- `playerInfo` = `*(0x1422DAF30)`, one global for the local player: +0x5ec actor handle, +0x5e9 / +0x1c8 "is set up",
  +0x5d4 control state (2, 3, 5), +0x118 control object (vtable), +0x138 movement object (vtable, +0x30 update),
  +0x410 / +0x418 / +0x420 sub-objects.
- Input -> control object, main thread, player-info update: game loop 0x1401F69CD -> 0x14034C986 -> 0x14034FB2C ->
  FUN_1403461c0 -> FUN_140370cd0 -> FUN_1403726f0 (writes the control object). The control object reads every
  input through **vfunc +0x58(this, inputId)** -> input record (byte [0] value, [2] new, [3] previous, [4] index,
  +8 table; the game writes [2] itself to force sprint). Ids: 0x11 / 0x12 left stick x / y (analog,
  FUN_1403704b0), 0x18 sprint, 0x0c another button. Control object fields: +0xd0 / +0xd4 stick, +0x134 stick
  magnitude, +0x100 stick + camera heading, +0x104 desired heading (camera-relative: atan2 of playerInfo+0x10's
  camera forward (+0x30, +0x38) + stick angle), +0x10c gait 0-4, +0x184 sprint state machine.
- Control object -> desire, main thread, per-actor update: 0x140AF8BB5 -> FUN_140bb4150 (player-control component;
  **returns unless playerInfo+0x5ec == its actor**) -> clears the desire (FUN_140b25880(state+0x240)), then
  state 2: FUN_14034e9b0 / 3: FUN_14034e470 / 5: playerInfo+0x138 vfunc +0x30, FUN_14034dbe0, FUN_14034df00 ->
  0x14034EA09 -> 0x140374028 -> 0x140373E23 writes the stick into the desire.
- Only the local player has that component (exec breakpoint on FUN_140bb4150 with a puppet present: one rcx).
  FUN_140ae3ff0(out, def, ..., asPlayer, noPlayerInfo): asPlayer && !noPlayerInfo writes playerInfo (+0x5e9, +0x4f8,
  +0x5ec, +0x1c8, +0x1c0) and creates the actor's +0xb8 and +0xd8 components from the player template
  (*(*(*(0x142AE0468)+0x18)+0x10) +0xb8 / +0xe8 descriptors, FUN_140597660 factory, vfunc +8 init, +0x18 activate).
- Jump: IS_ACTOR_JUMPING (0x140281BF0) = motion(*(actor+0x38))+0xc6f != 0, or (actor+0x88)+0x85d < 0 (~1.1 s per
  jump). IS_ACTOR_USING_LEDGE = motion+0xaa8 -> +0x48 -> +0xf8 != 0. A jump is not in the desire.
- playerInfo is created once in FUN_1401ee680: alloc 0x5f0 (FUN_14007d6c0), ctor FUN_140344f30, then
  FUN_140345a20(info, *(0x142AC4CA0)) and FUN_1403458f0(info). FUN_140345a20 allocates +0x410 / +0x418 / +0x420 /
  +0x408 and loads one **input mapper per context** from XML (vfunc +0x40): +0x118 input_foot.xml (the control object
  above), +0x130 input_cam, +0x120 input_death, +0x70 input_boat, +0x78 input_car, +0x80 input_wagon, +0x128
  input_inv, +0x138 input_horse, +0x60 input_pushcart, +0x68 input_train, +0x140 input_minigame. A mapper's vfunc
  +0x58(id) returns that input's record = RDR's CControllerState equivalent (horses use input_horse).
Plan (RDR's SwitchContext): per puppet a player-info + control object of its own, the control object's input fetch
(+0x58) answering from the remote's synced input values; around the puppet's player-info update and its
FUN_140bb4150, the global playerInfo pointer points at the puppet's, so the game's own player code drives the puppet
from the remote's buttons, stick and camera heading. Open: playerInfo construction / size, the +0xb8 / +0xd8
components on a puppet, which other threads read playerInfo during the swap.

## Remote players on the player code: WORKING (2026-11-21)
- Input records: the foot control's vfunc +0x58 = FUN_1403d9dd0: record = *(*(ctrl+0x20)) + id*16, 30 ids (0x00..0x1d):
  [0] invert mask, [1] per-input timer, [2] value, [3] previous; analog = ([2] ^ [0]) - 127.5. PC keys: space 0x18,
  shift 0x06, ctrl 0x10/0x1a, E 0x0f/0x1b, F 0x05/0x07, W/S stick 0x12, A/D stick 0x11 (0x7f centre).
- Control object: input factory FUN_1403d9520(type, owner), type 6 = on foot, 0x1b90 bytes (ctor FUN_1403705d0).
  Per frame (FUN_14034c830 -> FUN_14034f700): resets (+0x160, +0x18c, +0x104, +0x144, +0x100, +0x124, +0x120,
  +0x1a0), input step FUN_1403461c0 -> FUN_140370cd0 -> FUN_1403726f0, then **vfunc +0x28 (FUN_140372e50)** which
  computes the move vector +0x120/+0x124/+0x128 (gated by FUN_1403dc1a0(info+0x410)). The apply (vfunc +0x30 ->
  FUN_140373f70 -> FUN_140373d40) writes the desire from it: words 0x14..0x16 = +0x120.., 0x38 = +0x104, 0x34 =
  +0x108, gait byte = +0x10c.
- Behaviour: every actor's behaviour holder (actor+0x40, vt 0x141D20BD0, set up by FUN_140b09bd0) runs its active
  behaviour holder+0x388 each frame (FUN_140b0c920 -> FUN_140af8bd0 -> FUN_140af8b50). Its behaviour set holder+0x370
  (0x2050 bytes, FUN_140b6b9b0) embeds **MarstonBehave** (vt 0x141D26BB8, update = FUN_140bb4150) at +0x1950. The
  player's active behaviour is that MarstonBehave; NPC puppets had none. The player actor has no AI brain
  (actor+0x28 = 0).
- puppet_player.cpp: per puppet a copy of playerInfo (+0x118 own control copy, +0x5ec puppet handle, +0x5d4 2, own
  +0x408/+0x410/+0x418/+0x420), the control copy's +0x20 -> own records, the +0xb8/+0xd8 player components
  (FUN_140597660), holder+0x388 = its MarstonBehave; hooks FUN_140bb4150 and FUN_1403726f0 (15-byte PIC prologues).
  Each frame: records from the network, resets + FUN_1403726f0 + remote heading into +0x104 + vfunc +0x28, all with
  *(0x1422DAF30) pointing at the puppet's player-info; FUN_140bb4150 for the puppet runs in the same context.
- Verified: the puppet walks / sprints / stops / climbs onto the station porch roof with the remote; two copies with
  replayed key input: moving median 0.31 m, p95 0.89 m, 4.1% pulled, vertical mean 0.03 m.

## Game settings (2026-11-22)
- Files (the game's own, never written by us): %APPDATA%\.1911\Red Dead Redemption\title\options.xml
  (rage::LoadedOptions), graphicsOptions.xml (rage::GraphicsOptions), gabindings.xml (key bindings).
- Parser descriptors: LoadedOptions FUN_14061e630 (0x70 bytes: gameplay @0, display @4, controller @0x24, kbMouse
  @0x44, audio @0x54, MP fields @0x60..0x6d), sub-structures FUN_14061e8b0 / ea30 / ec00 / ede0 / efa0, GraphicsOptions
  FUN_140158580 (0x5c bytes). Each member descriptor holds its offset; the case-sensitive joaat of its name sits 8
  bytes before it, so every field is named for certain (store order in the registration is NOT declaration order).
  Full table: src/shared/game_options.h.
- Options menu object (rdrOptionsLayer, UI "OptionsLayer") keeps a LoadedOptions at +0x98 (+0x110 / +0x114 = -1
  "no override"). SyncOptionsFromGame FUN_140625f80 (live -> +0x98), SyncOptionsToGame FUN_140627370 (+0x98 -> live,
  sets +0x10b when something changed), menu close FUN_140624f70 = UI read FUN_140626c10, ToGame, save
  FUN_14061f410(layer+0x98) (options.xml via the parser, FUN_1400c1810). Startup gather + load: FUN_14061f170.
- Volumes are not in ToGame: audio category table *(0x142AE3380), stride 0x14, float at +0 = volume, index
  *(u16*)(category+0x28); SFX category *(0x142AE2E10), music *(0x142AE2E18) (FromGame reads them there).
- Graphics: live instance at 0x1422CA340. Graphics menu callbacks (FUN_1405d3ba0 registers them):
  ApplyCurrentGraphicsOptions FUN_1405d7260 = every handler in the std::map at *(0x142B67370) (node+0x28 = handler,
  vfunc +0x10(handler, pending GraphicsOptions = layer+0x2d8)), then save FUN_140158be0 (graphicsOptions.xml);
  ConfirmApplyChanges FUN_1405d7480 copies live -> pending.
- UI option ids (Scaleform): DisplayOption_*, ControlsOption_*, KBM_*, AudioOption_* (list in this file's history).
  The meaning of some enum values (FrameRateLimit, aaAntiAliasing, MotionBlurStyle, upscaler qualities) is not
  confirmed yet: the menu labels them, keeps unknown values as "Custom (n)", and offers a 15 s revert for graphics.

## Native menus (2026-11-22, RETIRED 2026-11-23 for the ImGui menu; still runs with [game] title_screen=1)
- Title mode boots the game's own front end inside our loop: Game::Init keeps the legals/logo controller, the original
  loading frame FUN_1405f4390 runs, the "loading"/"startscreen" movies are not stubbed, OurRun starts PressStart
  (t = FUN_1401e9c30(); FUN_140205900(t, "$/content/PressStart", 0x600, 0, 0); FUN_1402060b0(t, 0, 0, 0, 0);
  game+0x144 = t+0x374) and BootStep does not open the boot gate nor start the world load until
  GameflowRequestWorldLoad. With skip_videos=1 the title is up ~10 s after our loop starts (8 s legal pages).
  Enter = Play -> the mode list (Normal / Hardcore / Undead Nightmare); the Settings key is layout-dependent (on a
  QWERTZ keyboard the key labelled Y = scan code 0x2C) and opens the game's options (OptionsLayer) natively.
- Widget registry (FUN_1400ef100): root = *(uiMgr+0xa0); +8 buckets, +0x10 u16 count; node {+0 name, +8 u16 len,
  +0x10 widget, +0x18 next}. Widget +0x28 u16 flags (0x800 hidden; FUN_1400fe810(w, hide) toggles it and relayouts
  the parent: vt+0x218 parent, parent vt+0x2b8). Text widgets vt 0x141C61950 (key hash +0x88, vt+0x420 SetKeyByName).
- Class factories (name -> C++ ctor, FUN_1400f6e90 into *(0x142AAC8C0)+0x40): FUN_14063b5f0 (rdrOptionsLayer,
  rdrLobbyLayer, rdrPauseMenuScene, ...), FUN_140483cd0 (rdr2NetUI, rdrNetworkingMenu, NetMenu, NetPlaylistItem,
  UIFriendList, NetInvitesList, ...).
- Screen stack: FUN_1400f2d50(*(uiMgr+0x90), widget, 1) pushes (array +0x5a0, count +0x6a0) and calls widget
  vt+0x188 (activate); used e.g. by FUN_1404d97e0 for OL_NetworkingMenu.
- The ORIGINAL RDR1 MULTIPLAYER MENU is loaded (2660 widgets on the title; dump: build\bin\ui_widgets.txt):
  NetworkingLayerOffline (in PauseMenuScene, next to OptionsLayer): NetTabs {NetTab_Online, _Private, _Party, _LAN,
  _Invite, _Exit}, NetOfflineTabs, Net_ContentLayer.s1 {NetContent_Public, _Private, _LAN, _Party (list class
  vt 0x141C65420), OnlineInbox}, MPProfile (rank panel), NetLayer_Prompts. OL_NetworkingMenu (lobby, under
  UserInterface): LobbyTabs {NetTab_Games, NetTab_Players}, NetLobby_Prompts. Pause menu MP tabs exist hidden
  (PM_Network, PM_Leaderboards, PM_SocialClub, GameTab_ExitMp2Main; FUN_14061f8f0 hides them in single player).
- Pushing NetworkingLayerOffline with FUN_1400f2d50 on the title opened the pause scene shell (red tint, clock,
  "OPTIONS" header, prompts) but no networking content. Next: how PauseMenuScene selects its layer (the title's
  Settings path: "AUDIO_StartMenuItemSelected" / "PauseBrush3Begin"), then fill NetContent_* rows.
- (07:40, superseded) Filling the title Options' CHEATS rows from C++ worked, but taking over existing tabs was
  dropped for real custom menus (below). Row layout for reference: row = extras+0x98+i*0x3f0, +0x178 label,
  +0x218 value widget. Literal text on a text widget: +0x80 = 0, +0x88 = char*, vt+0x3d0.
- THE MENUS ARE DATA: SCXML files in content.rpf (extract: re/tools/rpf6.py, needs pycryptodome + zstandard from
  D:\Development\Tools\pylibs). Root "UserInterface.sc" <include>s every screen (Boot.sc = legals/title/mode list,
  pausemenu/PauseMenuScene.sc, Options.sc.xml, Net/OfflineMenu.sc, ...). Elements: UILayer, UIPanel, UIScrollableList,
  UIList, UILabel, UIOption, UIProgressBar, UIPromptStrip, UIButton (icon="{@UI.ACCEPT}"), class layers (rdrOptionsLayer
  ...); <transition event=...> with actions Enter/Exit/Focus/StackPush/SendEvent/SendDelayedEvent/PlaySound/
  SetFlashInt/StreamMovie and C++ calls ("HDRLayer.OnHDRStyleChanged()"); <ifdef expr="ULTIMATE"> build flags.
- Loader: FUN_1400ec440(name, ...) opens every .sc (cache table *0x142ABC0C0 {hash, data, size}, served as
  "memory:$%p,%d,%d:%s"; a name containing ':' is an absolute path). src/game/uifiles.cpp detours it (custom
  trampoline: the prologue's 2nd instruction is mov r15,[rip]) and serves: UserInterface.sc + <include
  src="rdmp/Main.sc">, Boot.sc with SinglePlayerList replaced by ui/native/MainMenuList.sc, rdmp/* from
  build/bin/ui/native. Reading a game stream: device vt+0x70 size, FUN_1400c7c20 read, FUN_1400c7e90 close.
- WORKS (08:10): title -> Play -> OUR main menu in the game's own style (Server Browser, Direct Connect, Multiplayer
  Settings, Settings, Quit). Settings opens the game's Options; our items raise UI events (rdmp.browser, rdmp.direct,
  rdmp.mpsettings) that reach our event hook. A plain UIPanel with movie="startscreen" draws no list: title-style
  lists must live inside RDRUIStartScreen2 (its C++ class drives the movie). Texts not in the game's string table
  are set at runtime by widget id (uifiles.cpp kTexts). Arrow keys = extended scan codes (E0 48/50).
- (08:30) The boot goes straight to our main menu: Boot.sc benchmarkComplete -> StartScreen2 (was StartScreen1, the
  "press Play" title), StartScreen2's Back = Enter(QuitGame) labelled Quit. Flash variables from C++ (uifiles.cpp
  FlashSet*; [debug] ui_exec=1 runs build\bin\ui_exec.txt lines live): RDRLOGO_target_alpha 0 hides the logo.
- Title logo = brush-letter DXT1 masks (white on black, tinted by the movie) embedded in the startscreen movie
  resource (flash.rpf payload 0x4D8DB2A4, 10.9 MB; texture records {+0 name ptr 0x50.., +8 u16 w, +0xa u16 h, +0xc
  fourcc, +0x34 data ptr 0x60..}, physical data = file end - 0xA00000): _brs_startscreen_z_0111 976x552 "RED",
  _0110 1248x548 "DEAD", _0117 1476x556 "REDEM", _0116 1368x552 (presumably "PTION"). startscreen_z_0104/_0107 =
  the Undead Nightmare logo. "RED DEAD MULTIPLAYER" = rebuild _0117/_0116 as MULTI / PLAYER from the game's own
  letters at runtime (U, L, Y composed) and patch them into the resource as it loads (load hook not found yet).
- Automation note: never send Esc while Claude controls the PC (any Esc stops the session). Keys: scan codes via
  SendInput only when RDR.exe is in front (DirectInput ignores virtual-key-only input).
- (2026-11-22, one menu, views) Pause scene menu column (pause_main movie "menu"): the scene builds it when it opens
  from the main list's entries shown at that moment (an entry hidden then gets no row; un-hiding later does not add
  one, hiding does remove one). menu.elements[i] = row i; a category list with flashObject="menu.elements[i]" draws as
  the submenu of row i (the game's Options tabs were menu.elements[5], its OPTIONS row). Our views (Options, server
  browser) hide every other entry so theirs is row 0 and use menu.elements[0]; the column then shows "OPTIONS" with its
  tabs under it. Disconnect closes the scene and re-opens it (rdmp.menu, posted ~0.4 s later: a push during the closing
  transition is lost) so the main menu's entries get rows.
- UIOption value: vt+0x410(w, 0) = index, vt+0x468(w, index, 0) sets it (FUN_140626c10 reads, FUN_1406262b0 writes);
  setting it raises the option's onchanged. Options_Header literal text works like other labels (+0x80 = 0, +0x88).
- Multiplayer targeting mode (ControlsOption_MPCombat_Mode): used only when *(0x142C456D0)+0x12E bit 8 (the game's own
  online session) is set (FUN_1406262b0 / FUN_140624740); ours never sets it, the row is hidden by the game anyway.
- Text entry = the cheat entry's mechanism (ExtrasLayer.OnKeyboardActivate FUN_140623270, frame FUN_140622a00, end
  FUN_1406234a0): keyboard K = *(0x142AC4748)+0x68 (+0x160 initial, +0x1c0 result, +0x220/+0x224 title/description
  hashes, +0x228 state 0 open / 1 accepted / 2 cancelled, +0x22c open, +0x230 platform keyboard vt+0 show(K+0x270) /
  vt+8 close, +0x280/+0x2b8/+0x2f0 strings, +0x328 max length); typed text = *(*(0x142893518)+0x68): +0 std::wstring,
  +0x20 allowed characters (the game's list includes . and :), +0x60 max length; FUN_1401fc820(wstr, wchar*, len)
  assigns. The box text is the game's dynamic string Enter_Cheat_Dialog: FUN_1400fb250(*(0x142C45608), key, fmt, ...)
  formats an existing dynamic entry (hash map at mgr+0x720), it cannot add keys. Typing and Backspace work on PC.
- "Return to main menu" in the game (AwaitRebootTransition, also the graphics RestartGame) restarts the process: game
  state 6 ends Game::Run and the game starts "PlayRDR.exe -restart" (not through RDR.exe's CreateProcessA import; the
  Rockstar layer), which starts a fresh RDR.exe without the mod. Our Disconnect therefore stays in-process (world kept,
  player in limbo). Leaving without an engine fade: EngineFadeToBlack brings the UI's FadeToBlack scene, which ends the
  pause (pauseEnd) and holds the UI stack (no HUD / pause push works) until a fade-in.
- Framework client shutdown: left to the static destructor at DLL unload (process exit) it crashed in the Framework's
  scripting module (scripting_catalog.h:359 via instance.cpp:217); NetShutdown now runs it when our game loop ends.
- (open) No mouse cursor in the in-game pause menu. The window's message pump (vt+0 of the window object, vtable
  0x14105A448; cursor part FUN_140ec4bb0) shows the OS cursor when the input manager *(0x142AAC8D8) has +0x290 set and
  the 1911.dll interface at +0x60 says so (vt+0x10, "cursor mode"; 1911.dll is the port's obfuscated layer, unreadable);
  else it hides it (ShowCursor loop, flag window+0xa8). Measured with GetCursorInfo: title = shown; in game = hidden,
  also in the pause menu with [sandbox] no_pause_freeze=1; with no_pause_freeze=0 the pause menu shows it. So
  something in Game::Update that runs when it sees state 3 (our pause hold, gameflow OurRun) keeps the mouse captured.
  Next: bisect what in Game::Update / the masked game-clock call (FUN_1405c5220) re-captures it (e.g. take the clock
  call out of the hold first), then give that part the real state 4.
- (open, 2026-11-22) The same pause hold also leaves the player's input live behind the in-game pause menu (mouse-look
  turns the camera, movement keys move the player). Tried: (a) DisablePlayerControl (actor comp+0x48e |= 0x7d) while
  the menu is open: logged, but the player still sprints and the camera turns (something restores it in the pause);
  (b) the game's own MP rule instead of state 3 - keep state 4 and set net+0x1634 (*(0x142C456B8)) while paused, so
  only the ~90 inlined "paused" tests (state 4 && (!net+0x1634 || DAT_142b0ebc8)) let the world run: crashes in
  Game::Update -> FUN_140472a02 -> null read at 0x1404bd02f (online-session code with no session objects), in game
  and on the title. Both reverted. Next: patch the "paused" tests that freeze the world (not input/camera) one by one,
  as done for the three render tests (gameflow.cpp InstallGameFlow step 5), then drop the state-3 hold; that should also
  give the cursor back.

## Disconnect: unloading the world (2026-11-22, [game] disconnect_unload=1, open)
- The game never unloads a level in-process: its "return to main menu" (AwaitRebootTransition, also the graphics
  RestartGame) restarts the process ("PlayRDR.exe -restart", started by the Rockstar layer, not RDR.exe's
  CreateProcessA import; the new copy has no mod); quitting returns from Game::Run and calls ExitProcess (0x14007FD48)
  with the level loaded. "net.DevSoftReset" (FUN_1401f38d0, game+0x12d bit 0x20 + 0x12e bit 8) is commented out in the
  UI files ("ResetNotSupported").
- But its level load restarts the session when one exists: game+0x12e |= 1 in game -> FUN_1401f38d0 -> FUN_1401f85b0
  (drains streaming 0x142AC50F8, waits on *(0x142C45780), renderer to loading mode: rm+0x34 = 1 with the frame mutex
  rm+0x48 / event rm+0x10 handshake at 0x1401F887F) -> FUN_1401f8a00: with a session (0x142AC2925 set) the block from
  0x1401F8BE3 releases it (session objects 0x142AD1CC8 / 0x142AD1F50 / 0x142AC5118, actors - the player too, scripts)
  before the common init at 0x1401F8FEE. Tested: in game, a new-game request reloads in-process (loadStart ->
  loadComplete), no crash, the player gone (our sandbox creates it only at the boot spawn).
- gameflow GameflowUnloadWorld uses it: request the restart (fader held black until the trigger ran), finish its load
  at once (an empty session), no scripts run meanwhile (mainthread.cpp skips the VM runner while parked: running them
  on the restarted, unfinished session crashed in the VM at 0x1401E4EB5 via FUN_1402066d0), the sandbox spawns nothing
  and the net client forgets puppets / horses / blips; a join requests another restart and runs the boot's phases.
- Open: (1) the empty session's terrain stays drawn behind the menu. Switching the renderer to loading mode ourselves
  (the handshake above) was undone within ~4 ms and the game died, also when done once ~1 s after the load's hand-back
  to the normal render; the loader fader held black (loader+0x25800 = 1) does not cover the normal render. The fader
  layer FadeToBlack (RDRUIFader, movie "fader": fadeVal / fadeRefresh / fadeColor; Enter-able, not a stack item; its
  onactivate also calls UIPlayer.Disable()) goes black with fadeVal 100 + fadeRefresh, but covers our menu column too
  (only the prompt strip stays above); moved below pause_main in the UI movie list (*0x142C45610, ui_exec "o") it is
  not drawn at all - the list is not plain draw order. (2) SOLVED: after a restart the player owner goh[808] (the
  static object 0x1422D9F50, vt 0x141C8B5E0) has generation 1 (handle 0x10328); the sandbox now reads the slot's
  generation at spawn (CurrentOwnerHandle). Join after an unload: the player spawns, the server's spawnPlayer works.
  (3) Re-entering the boot's Startup / StartScreen2 for the title background drew a broken menu column and the logo.
- Debug: ui_exec "w <addr> <off> <hex>" writes a byte at *(addr)+off; lines already in ui_exec.txt at start are no
  longer run (a stale "w" request re-ran a level load at every boot).
- Covering the empty session (2026-11-22, open). UI movie list *(0x142C45610): wrappers at +0x30 in draw order (0
  mapRenderProxy, 1 pause_main, ... 9 list, ... 28 startscreen, 30 fader, 31 loading, 34 popup, 35 effects), name -> slot
  through a hash (+0x170 buckets, +0x178 count, node {+0 name, +8 u8 slot, +0x10 next}) read by FUN_14011a000;
  advance FUN_140119f10 walks all slots (vt+0x18). Tried: (a) the title screen's background (startscreen BG): a
  letterbox frame (black bars, transparent middle) drawn above our menu; (b) FadeToBlack fader black (fadeVal 100,
  fadeRefresh) + pause_main and list moved above fader (ui_exec "u", hash renumbered): our menu over solid black,
  BUT a moved movie stops updating on screen (selection no longer moves; also after moving pause_main alone) - some
  per-slot state outside the array and the hash (no slot field in the wrappers: ui_exec "d"); (c) pause_main's
  pausetransition types are partial brush strokes. Next: find what keeps the per-slot draw/update state (the render
  side of the UI list) or draw our menu in a movie that is already above the fader (popup/loading are).
- Owner's idea (2026-11-22): run the game like MTA - load the world once at boot, hidden under our menu, so joining
  only connects and Disconnect only resets the session; needs the same cover.

## Keeping Esc and input from the game under our menu (2026-11-23, src/client/overlay.cpp)
* The game reads keys through DirectInput 8; its pause menu opens on the keyboard's DIK_ESCAPE. To keep it shut while
  the ImGui menu owns Esc: zero byte DIK_ESCAPE (1) of the 256-byte GetDeviceState buffer and drop GetDeviceData events
  with dwOfs == 1 (no mouse / joystick offset is 1), swallow WM_KEYDOWN / WM_KEYUP VK_ESCAPE in the subclassed window
  procedure and hand raw-input Esc to DefWindowProc. Only the window-message path is verified so far (a real Esc press
  is the owner's check).
* While the menu is up the whole keyboard and mouse are blocked the same way (state zeroed, buffered events dropped)
  and the client's set_input_lock holds the player; verified in game: W held behind the menu does not move him.

## Game fonts and title art (2026-11-23, src/client/rdr_assets.cpp, read at runtime, never shipped)
* Archives: RPF6, TOC AES-256-ECB applied 16 times (key in re/tools/rpf6.py), 20-byte big-endian entries; payloads
  are RSC5 (12-byte header) + zstd or plain zstd. RDR.exe's zlib 1.2.3 (inflateInit_ 0x140F021D0, inflate 0x140F01B80,
  inflateEnd 0x140F01FC0; Win64 z_stream, 0x58 bytes) decodes zstd frames while the global 0x14225B228 is set (1 from
  the start): fw::Host::inflate (fw_api v13) calls it the way the resource loader does (Z_SYNC_FLUSH).
* fonts.rpf = rage bitmap fonts: a glyph table (float 1.02, +4 size, +0x2C glyph count; 10-byte glyphs {u16 code,
  u16 0, u8 x, u8 y, u8 w, u8 h, s8 top from the baseline, s8 advance adjust}; then u32 page count and the index of
  each page's end) plus one 128 x 128 DXT5 DDS per page (coverage in alpha). Text fonts (glyph table: pages):
  - 0x0411E993 slab serif, size 31 (the game's menu face): 4EE9E283 08AF780F C3220EEC 501362D8 EA6D86F7 EF5113A7
    8CB5145E 2EEC2FDC
  - 0xBA922545 condensed, size 37: C47FB29E 1EBCC74D F7B13ADD 7093E1D6 84EDA8FA
  - 0xEAE379F1 small serif, size 20: D94CD6B0 DD3CC5A2 12513FF0 31CAD755
  The 512 x 512 pages and the 0xA35A5753 / 0x8DEC952B family are controller-button and icon fonts; 05BBE1DB /
  7F66C050 / DEDC033D look like shadow variants. Line metrics: take ascent / descent from letters and digits (a few
  symbols reach much further). Served to ImGui through a custom ImFontLoader (glyphs area-resampled to each size) until
  2026-11-23; the menu now uses Segoe UI (the loader is in git history: rdr_assets.cpp at e4668a42).
* The menus' Scaleform fonts (Redemption, RDR2Lucid, RDR2Narrow: *.charset_N.dds) sit inside the flash.rpf movies'
  serialized GFx graphs; their glyph metrics were not located (not needed: fonts.rpf has the faces).
* Title art: flash.rpf 0x4D8DB2A4 (startscreen): brush masks _brs_startscreen_z_0111 RED 976x552, _0110 DEAD
  1248x548, _0117 REDEM, _0116 PTION, brush strokes _0020 / _0023 / _0026, splatter _0069 (DXT1, white on black);
  _0127 / startscreen_z_0104 / _0107 Undead Nightmare. Texture records as above (name ptr 0x5.., data ptr 0x6..,
  physical = the last 0xA00000 bytes).

## Key bindings (2026-11-23, src/game/bindings.cpp)
* The game's own files (never written by us): %APPDATA%\.1911\Red Dead Redemption\title\gabindings.xml
  (GameActionBindings / DigitalActions / DigitalGameAction ActionName="@FOOT.JUMP" with MKb_Primary / MKb_Secondary
  {BindingType, Input}; KeyboardButton inputs are DirectInput scan codes).
* Manager *(0x142AAC8D0): +0x98 live std::map<std::string, action>, +0xE8 the working copy the game's keybind menu
  edits. Node: +0x19 is-nil, +0x20 key, +0x48 rebindable (saved), +0x50 std::string action name, +0x80 primary
  {i32 type, i32 input}, +0x88 secondary. Types as stored: -1 None, 2 KeyboardButton (MouseButton etc. read from known
  actions at runtime). Defaults: the table at 0x142B01250.
* FUN_14013AF90 = std::map assignment (dst, src). Load FUN_140138AE0: map = defaults, override from the XML, validate,
  save. Save FUN_140138510(manager) (also at the end of the options save FUN_14061F410); its fopen("w") through
  FUN_140EFE4B0 fails in our setup (gabindings.xml and options.xml both unchanged since 2026-11-03).
* Commit FUN_140138A70(manager): live = working, then FUN_1401388B0 rebuilds the input mapping (the live table alone is
  not read by the input system). The keybind menu closes with commit + save (FUN_140E49A10, "isInKeybindMenu").
  Our rebind: working = live, edit the working node, commit. Verified: Jump on J works at once and after a relaunch
  (reapplied from rdmp.ini [game_binds]).
* The options save fails the same way (options.xml unchanged too): the menu keeps changed game settings in rdmp.ini
  [game_options] and applies them at launch (frontend.cpp, once get_game_options succeeds).
* Quit: the game's own Quit calls ExitProcess with the level loaded; the engine shutdown after our loop waits forever
  with a world loaded, so the menu's Quit ends our loop, shuts the network client down, then ExitProcess(0).

## Weapons (2026-11-23, src/game/weapons.cpp)
* WeaponModel ids 0..31 (GET_WEAPON_ENUM_STRING_FROM_ENUM): table in src/shared/weapons.h; 39..52 are "Default*"
  category entries, 32..38 and 53+ NULL.
* GIVE_WEAPON_TO_ACTOR(actor, weapon, n, notify, hidden): with n = 0 the weapon is in the wheel but
  ACTOR_PUT_WEAPON_IN_HAND refuses it; with n = 1 a sidearm goes in hand at once. ACTOR_PUT_WEAPON_IN_HAND (handler
  0x1403BDDB0 -> 0x1403BBBF0 -> FUN_1403bb9f0 -> FUN_140340240(inventory, item, 1, inHand)) fails while the inventory
  is busy (FUN_140341e00) or the item is not found (FUN_14033d150); FUN_140341210 then refuses an item whose equip
  slot (item+0x38 vtable +0x30, 0..6) is not set in the bitmask at inventory +0x48e. The story state leaves the long-gun
  slots off, so repeaters / rifles / shotguns were given but never drawn (aiming drew nothing either):
  SET_EQUIP_SLOT_ENABLED(actor, slot, true) for 0..6 before the give fixes it (weapons.cpp EnableSlots; tested carbine
  and pump shotgun, local). GET_WEAPON_IN_HAND is -1 once the game holsters (a few seconds without aiming).
* Ammo: the reserve is per ammo type (GET_AMMOENUM_FOR_WEAPONENUM: Cattleman 7, carbine 8): ACTOR_SET_INV_AMMO /
  ACTOR_GET_INV_AMMO; ACTOR_SET_WEAPON_AMMO alone leaves the HUD at 0/0. These and the damage natives
  (GET_LAST_ATTACKER, GET_LAST_HIT_*, SET_ACTOR_INVULNERABILITY) are not registered in retail: called through
  scriptnatives.cpp kUnregistered.
* Controls (the 30 synced foot inputs): aim 0x19, fire 0x09 + 0x0d. So a puppet with the weapon in hand aims and fires
  from the remote's buttons; its aim direction is the camera of the player-info it runs with (to sync).
* Key bindings: aim = @GENERIC.TARGET, fire = @GENERIC.FIRE, weapon wheel = @RADIAL_MENU.SHOW_HIDE (Tab, scan 15).
* Weapon wheel slow motion: not the timestep (0x142273750 keeps the real frame time), not playerInfo+0x3d4 /
  +0x3d8 (Dead Eye's time scale, SET_DEADEYE_TIMESCALE); while the wheel is open playerInfo+0x104 gains 0x20000,
  +0x224 grows, +0x43c byte 0x01. Open.

## Aiming (2026-11-23, puppet_player.cpp / weapons.cpp)
* Aim point = the reticle target point (GET_RETICLE_TARGET_POINT, handler 0x140359640): actor +0xb8 component (a player
  component) +0x3810 (x, y, z, w), copies at +0x3800 / +0x3820. The camera position + 200 m along its forward, or the
  hit under the crosshair. Written for the local player only, every frame: game loop 0x1401F83CA -> FUN_140348600(info)
  -> FUN_140393f22 (0x14039400d; 0x14039cb1a while aiming). Read by the weapon code (0x14037db90 chain), AI/anim
  (0x140d16b34) and others. Synced as the Player transform aim point (PlayerState aimX/Y/Z, fw_api v16).
* Camera: gameplay camera = *(*(0x142C45738)+8): matrix +0x1d0 right, +0x1e0 up, +0x1f0 back (-forward), +0x200
  position. The control update FUN_1403726f0 -> FUN_1403d9320(info+0x10) copies -back into playerInfo +0x30 (camera
  forward) unless the byte at playerInfo +0x50 is set (cleared again at its end), and turns +0x30 / +0x38 into control
  +0x100 (stick + camera heading). +0x104 (desired heading) is only set while the stick is pressed.
* Aiming code never reads the camera matrix or playerInfo +0x30 directly (read/write watches, watch.cpp
  ArmAccessWatch): it works from copies / the reticle point.
* A puppet with the aim input held stays in the "weapon ready" pose: the local player's aim mode comes from per-frame
  steps a puppet does not run (game loop 0x1401F8344: FUN_14034a6d0(info), FUN_140392f00(component), FUN_140348600).
  Running those in the puppet's context did not help. What works: SET_FORCE_PLAYER_AIM_MODE's flag, playerInfo +0x3bc
  bit 0x02 (handler 0x140AD8600), on the puppet's player-info while the remote holds aim -> full aim pose.
* In aim mode the player code does not turn the puppet from the control heading (+0x100 / +0x104 right, body still):
  SET_ACTOR_HEADING towards the aim point each frame does (heading h: the actor faces (-sin h, -cos h)). Verified with
  two copies, the aim point put to either side of the remote: the puppet aims at it.
* playerInfo +0x3e4 bit 0 / +0x3e0 are set by the native next to it (0x140AD8640, a zoom / aim-camera toggle).

### Aiming, part 2 (2026-11-24)
* Drift-and-reset bug (puppet turned away for ~0.8 s every ~2.4 s, then snapped back): puppet_control.cpp's standing
  "face snap" eased the puppet to the remote's synced body heading while weapons.cpp turned it to the aim yaw. Now both
  use the synced (interpolated) body heading; while aiming it is applied each frame (MTA: SetTargetRotation in keysync).
* The aim point is interpolated in remote_timeline.h Interpolate (same delay / smoothness as the position), not eased.
* MTA (mtasa-blue CNetAPI / CClientPed): puresync every TICK_RATE carries arm angle (16 bit) and, while aim or fire is
  held, origin + direction; keysync is sent on any button change or a > 0.05 rad aim change; the receiver interpolates
  arm and target linearly over TICK_RATE_AIM (SetAimInterpolated / SetTargetTarget) and sets the camera rotation.
* Camera exists twice, both rows right / up / back / position: frame camera *(*(0x142C45738)+8) +0x1d0 and camera
  instance *(*(0x142C45738)+0x28) +0x10 (+0x130 a distance). puppet_player.cpp WithCamera swaps both around a puppet's
  update while its remote aims (eye = remote position + 1.6 m, forward = towards their aim point).
* Aim matrices of the +0xb8 player component: +0x3710 / +0x3750 / +0x3790 / +0x37d0 (+0x3740 = camera position),
  written by FUN_140393550 (called first in FUN_140348600) from the camera INSTANCE; +0x3690.. +0x3700 derived
  angles / sines (+0x36e4 = 90 deg + pitch). With both cameras swapped the puppet's matrices match the remote's view,
  but its arm still aims level: the arm pitch comes from elsewhere. Candidate: FUN_14037da20 (camera update, vfunc
  +0xf0 chain of the camera instance) writes aim parameters through *(*(camera+0x620)+0x30)+8 (+0x320 target point,
  +0x330 target, +0x350 / +0x358 two angles) for the camera's target actor only.
* Aim mode: RDR does not enter it from the aim button in the player code; the camera switches to its aim camera and the
  player follows. With the button, the remote's camera swapped into every step and the body heading synced, a puppet
  still stays in the "weapon ready" pose; playerInfo +0x3bc bit 0x02 (SET_FORCE_PLAYER_AIM_MODE) mirrors the remote's
  aim state (on while they hold aim with a weapon in hand) and gives the real aim pose. (One run aimed without it, not
  reproduced.)
* Test tooling: [debug] aim_hold, aim_hold_point / _yaw / _sweep / _pitch / _pitch_swing, aim_trace, exec_watch;
  watch.cpp ArmAccessWatch. Memory snapshots of the local actor 2 hops deep at three camera pitches showed no pitch
  value there; findpitch-style search found the component block above.

### Weapon state sync (2026-11-24, puppet_player.cpp / weapons.cpp, [debug] state_probe)
* A player's weapon state, as the game keeps it (state_probe while drawing, firing, reloading, aiming, holstering):
  - aim state: *(playerInfo + 0x410) + 0x14 (GET_PLAYER_ZOOM_STATE, handler 0x140AD86A0): 0 none, 2 aiming (set the
    frame the aim input goes down);
  - weapon-ready countdown: playerInfo + 0x3e0 (seconds): 3.0 on draw / shot / aim release, counts down, negative while
    aiming; when it runs out the game holsters (GET_WEAPON_IN_HAND -1, ACTOR_IS_HOLSTERED 1 ~0.6 s later);
  - IS_WEAPON_DRAWN, IS_ACTOR_RELOADING (one round per ~0.25 s), IS_ACTOR_SHOOTING (one frame per shot);
  - clip: ACTOR_GET_WEAPON_AMMO (weapon ammo = rounds in the clip); reserve ACTOR_GET_INV_AMMO by ammo type;
  - inputs: fire 0x09 + 0x0d, aim 0x19, reload 0x0a + 0x0e + 0x17 (R); a hip-fire press without aim does nothing.
  These natives are not registered in retail: scriptnatives.cpp kUnregistered.
* GET_PLAYER_COMBATMODE = camera instance +0x8f8 (a camera setting, not the weapon state).
* The local player's on-foot player-info frame (FUN_14034f700, from FUN_14034c830) after the control update:
  inventory input mapper (info+0x128) vfunc +0x28, control vfunc +0x28, sub410+0xc bit 4 from control +0x10c == 4,
  FUN_14034b3d0(info) (actions: the fire input is read here, 0x140348D07), FUN_14034cae0(info, 0) (weapon state
  machine: +0x3e0 countdown, holster, aim mode from the aim state, +0x504 weapon state 0..4), FUN_140350900(info).
  Puppets now run these three in their context (the countdown never moved and nothing fired before).
* Sync: PlayerState / Player transform aimState, weaponFlags (drawn, reloading), readyTicks (1/20 s), shots (counter:
  clip went down outside a reload), clip. The puppet gets the aim state in its sub410+0x14, the countdown in +0x3e0
  (only ever ahead of zero: the game holsters when its own countdown crosses zero; a remote without a weapon out sets
  it to 0.05), one 2-frame fire press per new shot (clip set to the remote's + pending shots), a reload press when
  the remote starts reloading. Aim mode then follows from the game's own state machine: the +0x3bc force bit is gone.
* Measured with two copies (~20 fps each on one PC): holster / draw / aim 30-60 ms, shots 110-160 ms, reload 95-210 ms.
* Open: arm pitch (puppet aims level); FUN_14034b3d0 / the inventory mapper at info+0x128 are the LOCAL player's
  objects shared through the copied player-info: check that a puppet does not react to the local weapon wheel.

### Weapon-wheel crosstalk and arm pitch (2026-11-24)
* Input mappers in playerInfo (all: +0x20 record set, +0x40 owner): +0x60 pushcart, +0x68 train, +0x70 boat, +0x78
  car, +0x80 wagon, +0x118 foot, +0x120 death, +0x128 inventory, +0x130 camera, +0x138 horse, +0x140 minigame.
  A puppet's copied player-info pointed at the LOCAL death / inventory / camera mappers, and the puppet now runs the
  actions / weapon frame that read them: BuildContext gives each puppet private copies (object + a snapshot of the
  records, never updated). Checked: the local weapon wheel (Tab = foot input 0x00) and reload do not change the
  puppet's state.
* Arm pitch, still open:
  - The arm pose ends up in the skeleton (actor +0xc8 -> +0x8 -> +0x2a8: bone matrices); an aim blend weight sits in
    the animation network (*(*(motion+0x3b0)+0x150)+0x280, 0 -> 1 from level to fully down), written via
    FUN_140cd8d30 from the aim task (0x140D1D2BA, weight +0x404, clip +0x3f8, set at 0x140d16f41..).
  - The aim task FUN_140d169a0 (task +8 = motion; reached from motion +0xaa8 -> +0x8) takes its target (+0x390) from
    the actor's reticle point / aim matrices on its PLAYER branch (actor +0x118 & 3 == 3 and +0x112 & 1; local 0xa3,
    puppet 0x02); other actors keep an AI-set target. The puppet's task target already points along the remote's
    pitch (from the swapped camera), but its arm stays level.
  - Setting the player bit on the puppet (with or without the aim-mode bit +0x3bc) makes it lower the gun to the hip:
    the player branch also depends on the local camera's aim state. Next: what the player branch reads after the
    target (0x140d16c10 on: [[motion+0xaa8]+0x20]+0x30 lock-on, [[motion+0xaa8]+0x28]+0x30 mode 2..4 camera path,
    the 0x140d16f41 weight code), or drive the blend weight from the remote's pitch.
  - pitch_probe=1 (watch the blend weight) and exec_watch helped here; the mouse only reaches a test copy right after
    a click in it, then often stops; aim_hold_point=1 with aim_hold_pitch gives a mouse-free test point.

### Arm pitch, solved (2026-11-24, puppet_player.cpp AimTargetHook / AimResetHook)
* Local vs puppet aim task (both aiming, aim_hold=-1 makes every copy hold aim): the local task has +0x3b8 = 5,
  +0x5d7 bit 0x10, aim angles +0x370 / +0x374 (yaw / pitch, rad), clip +0x3f8, weights +0x400 / +0x404, state +0x410
  = 2; the puppet's had all of it zero. The update (0x140d18097) enters the aim-pose state only with +0x3b8 != 0.
* +0x3b8 = 5 comes from FUN_140d149d0(task, hasPosition = 1, handle, &position, a5, a6) (it starts by clearing
  +0x3b8; with a position it copies it to +0x390 / +0x3a0 and sets 1 then 5; with a position the stack arguments are
  unused). The player behaviour calls it every frame (0x140b632b7 / 0x140b63586); for a puppet without a position.
* FUN_140b62a50(behaviour, request, flag) then clears +0x3b8 again every frame for any actor that is not the player
  (actor +0x118 & 3 != 3) whose task is in mode +0x3bc = 8 / 12; for the player it skips that.
* Fix: detour FUN_140d149d0 (prologue 40 53 48 83 EC 60 41 8B C0 48 8B D9): for the task of a puppet whose remote
  aims, call it with the remote's aim point and hasPosition 1. Detour FUN_140b62a50 (prologue 48 89 5C 24 10 48 89 6C
  24 18 48 89 74 24 20): for that puppet, set the player bit (actor +0x118 bit 0) around the call only. The task then
  computes its yaw / pitch from the remote's point and the game poses the arm (checked: remote looking 66 deg down ->
  puppet pitch -47 deg, gun at the floor in front; test point 40 deg up -> pitch +27 deg). Setting the player bit
  permanently instead makes the puppet lower its gun (other player paths need the local camera).
* Debug: [debug] auto_weapon=<id> gives the local player that weapon 3 s after spawning (tests without the UI).


### Damage sync (2026-11-24, weapons.cpp PollLocalHit, client.cpp LocalDamage, server api_weapons.cpp)
* As in MTA the victim's own game decides: a remote's puppet fires real bullets in the victim's game, the victim's
  health drops there, and that client reports it. Every frame the local health (actor +0x60 -> +0x20) is compared with
  the last; a drop reads GET_LAST_ATTACKER (the puppet's goh handle -> the remote's player id), GET_LAST_HIT_WEAPON,
  GET_LAST_HIT_ZONE(actor, int*) and CLEAR_LAST_HIT. A rifle / revolver body hit takes 14.5 at default health 100.
* fw_api v18 `local_damage` -> client event `clientPlayerDamage` (EmitReservedSync: a handler returning false vetoes;
  the health is put back, a lethal hit is not cancellable) -> Owner fields dmgSeq / dmgAttacker / dmgWeapon /
  dmgBodyPart / dmgLoss -> server `playerDamage`, and the last hit within 5 s becomes `playerWasted`'s killer.
  A script's setElementHealth is not a hit (ExpectLocalHealth). Verified with two copies: hits, cancel (31 cancelled
  hits, health back each time, no server event), killer and weapon on playerWasted.
* Puppets stay invulnerable (SET_ACTOR_INVULNERABILITY): that blocks only damage *to* them; their bullets still hurt
  (measured: 21 hits from an invulnerable puppet). Not the faction either: puppet and local player are both
  GET_ACTOR_FACTION 2, and hits land without SET_FACTION_STATUS_TO_INDIVIDUAL_ACTOR (args: faction, actor, status
  0..6, 7 = none).
* Two players standing ~1 m apart (both spawned on one point) cannot shoot each other: the shot never goes off (no
  fire event). The spawner now spreads joining players 4 m apart.
* The bullet: the fire animation's event (dispatcher FUN_1403019b0 over the weapon object's clip events, +0x8f8
  delegate) calls FUN_140302090 per shot, which fills a bullet record (FUN_140320180). Puppets go through the same
  path with their own weapon object. FIRE_PROJECTILE (0x1403BECB0 -> FUN_1403ba970, weapon name string) made no
  damaging bullet from a puppet.
* FIXED by bullet sync (shots.cpp, below). Was: in a two-copy test one copy's puppet often fired only part of the remote's shots (sometimes none) while the
  other copy's fires every one; which copy varies by run. Not the puppet's clip (kept +1 for 400 ms after a press now),
  not frame rate, not local hits on the puppet, not when its player context was copied, not the fire-gate fields
  (sub410 +0x14/+0x18/+0x1c/+0x20, info +0x1c8/+0x244/+0x3bc..+0x3be identical in both), not a longer press. The
  press reaches the fire code (FUN_1403489ae: 0x140348d10) and the mode-2 path (0x140349115) runs; the drop is after.
  [debug] exec_bps=0x..,0x.. arms up to 4 execute breakpoints (logs rcx / rdx / r8 / rax / return / playerInfo).

### Bullet sync (2026-11-24, shots.cpp)
* FUN_140302090(weapon object, fire event) is one shot: owner actor handle at weapon +0x20; for a non-player actor
  (+0x118 & 2 clear) it fires only while its aim task is in mode 2..4; the clip (+0x12c, float) must hold the event's
  cost (+0x64) or the shot is skipped (the event index is parked, +0x140); it takes the round, returns early when
  +0x120 bit 8 is set (bit 9 then), takes a bullet record (FUN_1403073a0), fills it (FUN_140320180: the event's
  projectile list +0x70, count +0x78), spreads each pellet (random, the weapon's +0x310.. muzzle data) and launches
  them (FUN_140302a50). The fire animation's dispatcher (FUN_1403019b0) calls it through the delegate at +0x8f8 with
  an event from the clip definition (*(+0x28) +0x30[+0x30 index]: events +0x98, count +0xa0).
* The weapon object: actor +0x70 -> +0x80 (the weapon in hand; +0x460 when none) -> vfunc +0xd8 -> +0xa0 (what
  IS_ACTOR_SHOOTING tests, +0x120 bit 0).
* Like MTA's bullet sync, each remote shot (the shots counter in their weapon state) is fired from their puppet by
  calling FUN_140302090 with its weapon object and first fire event (a round put in the clip if it is empty); the
  puppet's own animation calls are dropped by a detour, so there is exactly one bullet per shot. The bullet leaves
  the puppet's gun, which points where the remote aims (aim sync). Two copies: 12 of 20 and 26 of 38 synced shots hit,
  the misses mostly while the target was dead or respawning. Not checked by eye (screen locked): muzzle flash and
  sound of synced shots. [debug] shot_probe=1 logs every shot event and synced shot.
* Not yet MTA's full bullet sync: the origin and target of the shooter's own bullet are not sent, the puppet's aim
  stands in for them.

### Melee (2026-11-24, open)
* A puppet never raises its fists or punches: its records do get the remote's fire / aim presses (diag line "fire
  frames / aim frames", 300 / 1700 a minute in a fist test) and its aim mode is 0x48, but the player code starts no
  melee. Fixed on the way: fire / reload came from the shot counter for any remote with a weapon state (fists and
  knife have no shots, so no punch ever reached the puppet): now only with a firearm (weapons::IsGun); and a press is
  reported for at least 120 ms (the state goes out at the network rate, a tap between two sends was lost).
* Fist stance is not the gun aim state (the remote reports aim state 0 while in it). Not it either: FUN_140ac8df0 in
  the local-player part of the game loop (copies the player position into *0x142ad1cc0 + 0x1be0). Not yet run for
  puppets there: FUN_140392f00(actor +0xb8 component, aim state == 2 || aim task +0x80 -> +0x555 & 1).
* The game has its own multiplayer melee: strings NetMelee::RemoteDamageEvent / RemoteKnockoutEvent, MPMeleeDamage,
  PlayerMeleeTargeting, FindMeleeTarget*Weight (camera angle, faction, distance), eCameraMeleeTargeting.
* [debug] aim_hold_period_ms=N holds the test aim only the first half of every N ms (to snapshot in / out of a
  stance in one process).
* Puppets with fists now take the melee lock-on path (the remote's aim button, camera swap, reticle / aim steps), not
  verified: in the automatic test the copies' real cameras never face each other, so no melee target is locked and no
  punch connects at all (0 hits either way at 1 m); needs a test with real mouse input.

### Damage decided in the damage function (2026-11-24, shots.cpp ApplyDamageHook, netclient LocalDamageFromHook)
* The local player's hits go through FUN_140ae5a40 too: the hook asks the client first (clientPlayerDamage, then the
  report to the server) and skips the call when it is cancelled, so a lethal hit can be cancelled and nothing lands.
  Hit data from the health component: weapon = the 8th argument (+0x140 afterwards, GET_LAST_HIT_WEAPON), zone =
  +0x120 when +0x138 is set (GET_LAST_HIT_ZONE), attacker = the 3rd argument (an actor handle; +0xa0 afterwards).
  Verified: 14 hits cancelled in a row, health stayed 100, nothing reached the server. The health poll still reports
  drops no hit explains (falls, fire), skipping the 250 ms after a decided hit.

### Hit reactions (2026-11-24, shots.cpp ApplyDamageHook)
* Damage: the hit handler (chunk 0x140ae7640) skips FUN_140ae5a40 for an invulnerable victim (health component +0x150
  bit 0x100: only the hit is recorded) and otherwise calls FUN_140ae5a40(health component, damage, attacker, ...),
  which applies it and plays the reaction. Puppets are no longer invulnerable; a detour lets our hit run (damage
  clamped below lethal) and puts the health back, so the puppet shows the game's own hit reaction (seen: clutching the
  wound) and never dies here. The player's faction treats each puppet as hostile
  (SET_FACTION_STATUS_TO_INDIVIDUAL_ACTOR(2, puppet, [debug] puppet_faction_status, default 0)).
* [debug] aim_hold_target also steers the test copy's own shots at the other player (its reticle point, comp +0x3800
  .. +0x3820, for the shot): its camera does not turn there, so without it no local shot ever hits a puppet.

### Test harness aiming (2026-11-24) and melee, continued
* [debug] aim_hold_target=1 now also turns the test copy's player to face the other player (SET_ACTOR_HEADING when more
  than 20 deg off; every frame cancels punches) and steers its own shots at them (reticle point for the shot).
* The camera cannot be pointed from outside: both camera matrices are rebuilt every frame (writes do not stick), the
  camera instance +0x7e4 (= atan2(-fx, -fz), with a position at +0x7d0 and a direction at +0x7c0) is derived, and the
  camera mapper (info +0x130, update FUN_1403f60a0 = vfunc +0x20) leaves its look rate at +0x68 / +0x6c (stick -1..1;
  mouse mode FUN_1403f61b0: the mouse counts) but overwriting it after the update moved nothing while aiming.
* Melee at 0.8 m (spawn spacing; note the build re-stages resources/spawner, so edit build/bin after building): the
  local player punches into the puppet's body, but only 1 punch in ~90 s reached FUN_140ae5a40 (punch damage seems to
  go another way), and the puppet stays relaxed (no fist stance, no punches) although its records get the attack and
  aim presses (465 / 2500 frames). Two pieces left: the player's fist mode for a puppet, and the punch damage path.

### Duel test and bullet start points (2026-11-24)
* resources/spawner DUEL_DISTANCE > 0 (testing): the first two players spawn facing each other along the platform
  (6 m, the second 1.5 m to the side so each camera sees the other). Real crosshairs, no faked aim: the debug
  aim_hold_target fakes the sent aim point and must stay off for sync tests (it made one game count hits the other
  never saw).
* A player's bullet starts at their camera, over the shoulder, not at their gun. Replaying a remote's shot from the
  puppet's gun toward their crosshair point hit players the shooter missed (the camera ray passed beside them, the
  gun ray went through). Now (fw_api v19) every state carries the camera position (camX..) and a synced shot is fired
  with the camera swapped to that position, looking at the crosshair point, and the puppet's reticle point set to it
  (shots.cpp ShotLine): MTA's bullet sync start / end. Duel, real aim: the shooter's hits on the puppet at 24.5, 30.6,
  32.1, 38.1 s matched the victim's damage at 24.6, 30.6, 32.2, 38.2 s; about half of the shooter's other hits were
  not hits in the victim's game (both bodies stagger on their own after a hit, so they stand apart for a moment).

### Measuring the sync (2026-11-24, [debug] sync_probe, move_test, tools/syncdiff.py)
* sync_probe=1 logs every 100 ms tick of the shared clock the local player's and each puppet's state (position,
  heading, health, weapon, reticle point, 14 state natives, ground probe, controller); tools/syncdiff.py pairs a player
  with their puppet in the other copy at the best-fitting lag. move_test=<copy> drives that copy's player with a 12 s
  input pattern (walk, sprint, stop, a 0x18 press, crouch 0x10, turning); the jump and crouch ids in it are wrong
  (neither triggered).
* First results (copy 1 running the pattern, copy 2 standing):
  - moving: best lag 200-700 ms, median error 1.15 m (0.47 m of it height), gait differs 25-42%;
  - standing: the puppet 0.49 m above the player (under the 0.5 m "other level" threshold, never corrected);
    [net] puppet_level_m=0.05 brings it to +0.05 m;
  - the puppet is practically never "on ground" (IS_ACTOR_ON_GROUND = character controller actor +0x88 -> +0x716),
    standing or moving, while the player is 99%. The controller (same class, vt 0x141CC97D0) is updated for the puppet
    (FUN_140553340, which runs the ground probe FUN_14057f5a0 and writes +0x716 at 0x14057F6D7), but its probe block
    (+0x6f0..+0x714) stays "no hit" (distance -1, ground -1000) even at the right height; the player's holds the hit
    (distance 0.40 = its origin above the ground). The player code reads that flag (input gate 0x1403dc210, actions
    0x14034b3d0, 0x140350580): a puppet's own player code believes it is in the air. OPEN: why its probe misses.

### Puppets on the ground (2026-11-24, puppet_player.cpp UpdateLevelHook / GroundProbeHook)
* Each frame the actor update (FUN_140abf77d) asks FUN_140ac1350(?, actor, ...) whether the actor gets the full update;
  the answer goes to actor +0x112 bit 6 and +0x148 bit 0x08000000, and a change switches the character controller's
  mode (FUN_140ac8280; coming back resets its ground state, FUN_1405528e0). In the reduced update the controller never
  probes for ground (probe block distance -1): a standing puppet got it, so its player code thought it was in the air.
  The player always gets the full update. Puppets now always do too (the decision returns 1 for them), and their
  ground probe (FUN_14057f5a0) runs with their player bit set (without it the probe never hit, even at the right
  height). [net] puppet_full_update=0 turns both off.
* Moving puppet (move_test): position error median 1.15 -> 0.19 m, height -0.47 -> -0.01 m, on ground 5% -> 58%. A
  standing puppet next to the crates at the spawn still sits 0.66 m high (pushed on top of them?), on ground 2%: open.

### MTA-style position correction (2026-11-25, puppet_control.cpp, [net] puppet_correction=mta)
* As CClientPed::UpdateTargetPosition: the target is the newest received state (not the interpolated past); each
  frame closes 1 - exp(-dt / 0.1 s) of the remaining error in all three axes, plus the remote's velocity x dt (a nudge
  replaces the frame's own animation motion), facing = the remote's; warp past 3 m + 0.5 s x speed. Gaps under
  0.05 m ([net] puppet_correct_min_m) are left alone: every transform message (NudgePuppet, any flags) resets the
  character controller's ground state, so nudging every frame kept the puppet "in the air".
* Measured (move_test, sync_probe; the probe now also logs the newest received state, "SP N", so syncdiff splits the
  delay): moving puppet position median 1.15 -> 0.05 m, height -0.47 -> 0.00 m, on ground 5% -> 75%, and no delay of
  its own (network 100 ms, puppet 100 ms: probe ticks are 100 ms). Standing puppet at a clean spot: 0.00 m, on
  ground as the player. The earlier +0.5 / +0.66 m standing offsets were the spawner putting the second player on the
  crates at -z of the spawn (it now spreads players along +z).
* Not explained yet: copy 2 receives ~25 states / s while ~40 / s are sent; gait still differs ~30% of the time.

### Shots as events (2026-11-25, shared/shot.h, fw_api v20)
* MTA's bullet sync: when the local player's shot function runs (shots.cpp ShootHook, their weapon), the shot's line
  (camera position -> crosshair point) goes to the server at once as the reliable RPC RDMP::ShotFired; the server
  stamps the shooter (Sender::Avatar) and relays it to everyone else; their games fire it from the shooter's puppet
  when it arrives (netclient FireRemoteShots -> FirePuppetShot along the line, a round put in the clip). The shot
  counter in the transform only plays the puppet's fire animation now.
* Duel, real aim: a shot reaches the other game in 17-48 ms (was the next transform, 100 ms or more); the shooter's
  hits at 14.69 / 16.22 / 17.79 / 22.32 s were the victim's damage at 14.75 / 16.25 / 17.81 / 22.35 s.

### Cover, crouch and sprint as states (2026-11-25, puppet_player.cpp StepStance, [debug] input_probe)
MTA does not trust buttons with toggles; neither do we now.
- **Stance word**: character controller (actor+0x88) +0xb40. Nibble 0xf0 == 0x10 is IS_ACTOR_CROUCHING (0x140281B40);
  nibble 0xf00 == 0x100 is in cover (the on-foot code FUN_140372e50 tests it); seen 0x111 in low cover, 0x1111 after
  input 0x06 in cover. Setter FUN_14027caf0(cc, stance, immediate), used only by the behaviour node FUN_140d7e2c0.
- **Inputs, measured** (input_probe drove the local player's records and logged the word): 0x05 = take / leave cover
  (a tap enters when cover is near, a second tap leaves). Nothing else changes the crouch nibble, tapped or held for
  1.5 s: on PC 0x10 / 0x1a (Ctrl) do not crouch. RDR's crouch is the low cover stance, so syncing cover covers crouch.
- **Sent**: WeaponState flag 4 (kInCover) in weaponFlags (now 3 bits). The receiver acts only on a state that held
  300 ms (the word leaves the cover value for a frame or two inside cover moves), at most every 1.5 s. The remote's raw
  0x05 is not replayed. Leaving = a 200 ms tap of 0x05 on the puppet.
- **(Solved below, "Puppets take cover".) A puppet did not take cover.** A tap of 0x05 on its records does nothing. ATTACH_PLAYER_TO_COVER (0x140AD8730,
  args [1] mode / [2]), called inside the puppet's context switch so it acts on the puppet, does not work either. Mode 0
  sets cc+0xadc |= 2 and starts the cover behaviour FUN_140d29720(*(*(motion+0xaa8)+0x18), 1). Non-zero mode runs the
  controller's cover search FUN_14055abb0(cc, 1) -> FUN_14056e530 first. FUN_14056e530 writes the cover point
  cc+0x990/+0x9a0, the candidate count cc+0xad9 and the stance, and needs *(*(cc+0x10)+0x38)+0xad4 > 0 (cover candidates,
  filled elsewhere: next suspect, the local-player-only part of the frame).
- **Sprint**: the remote's gait (desire gait 0 stand, 1 walk, 4 sprint, already in the transform) is written into the
  puppet's control object +0x10c after its input step and before vfunc +0x28 builds the move vector, whenever both are
  moving. The sprint tap rhythm replayed over the network no longer decides the gait.
- **Hit reactions**: none on a puppet whose remote aims (MTA's rule); its health is not touched either.

### Smooth moving puppets: corrections that keep the ground (2026-11-25, sandbox.cpp NudgePuppet)
* The old move_test walked one world direction and spent most of the run against a wall (position errors flat over
  every lag = standing). It now turns all the time (a circle per 12 s loop).
* Measured moving: position 0.06 m median and no delay beyond the network (100 ms), but **on ground only 56%**: every
  MTA-style per-frame nudge is a transform message, and that resets the character controller's ground state.
* Tried: deadband 0.25 m (0.11 m, ground 61%: the facing check still nudged while turning); steering, the desired
  heading bent toward the remote ([net] puppet_steer=1, gain / max bend / max gap configurable): ground 80-89% but
  0.31 m and 7-10 deg behind, as the puppet's own turn rate lags a turning remote.
* Fix: NudgePuppet saves the controller's probe block and on-ground byte (cc+0x6f0..+0x717) before the message and
  puts them back after ([debug] nudge_keep_ground=1). Moving puppet: **on ground 100%** (261 of 262 ticks), position
  0.05 m median, heading 1.8 deg, lag = network. Steering stays off by default.

## Leftover network-player code (clone actors) (2026-11-25, read-only RE)
How the console MP applied a remote player's state to its actor (RDR's counterpart of MTA's remote `CPlayerPed`).
Everything below hangs off a **NetGOHActor** (0x7f0 bytes, one per networked actor); nothing runs without one.

**The net object**
* Clone creation: the NetGOHActor type object (vt 0x141CBA5C0: GetName FUN_1404adf00 "NetGOHActor", type id
  DAT_142278ec8), slot +0x10 = **FUN_1404917b0(type, createMsg)**. It spawns the actor with FUN_140221c20(..., actor
  type msg+0x72, flags msg+0x60 **| 8**, ...) and names it "remote_plyr" / "rem_%s" (the gamer name) when flags & 4.
  Then it calls FUN_140219410(info, actor, 1) (pool DAT_142c82670; ctor **FUN_14048d250**; main vt **0x141CB97A0**;
  target interface vt 0x141CB9720 at +0x80) and runs the owner gather once.
* Spawn flags -> goh +0xca (FUN_1402646f0): bit0 = flag 4 (player, -> asPlayer), bit1 = flag 2, bit2 = flag 1,
  **bit3 = flag 8 = network clone**, which becomes the factory FUN_140ae3ff0's noPlayerInfo. So `noPlayerInfo` is the
  clone flag. A remote player is an as-player actor (player model and components) **without** a playerInfo, so it has
  no MarstonBehave input. Only FUN_1404917b0 sets flag 8.
* netobj +0x5a bit0 = IsLocal (owner). FUN_14048ede0 / FUN_1404b5ab0 copy it to actor +0x118 bit1 and set the actor
  attributes "IsLocal" / "WasLocal" (FUN_1402e82c0 on DAT_142ac44c0+0x19a0). Other fields: +0x1b0 = actor handle,
  +0x1f0 = kind (1 / 2 / 3). A net object is looked up from its actor through the map DAT_142b586f8 / DAT_142b58700.
* The sync schema (built by FUN_14049a080 into DAT_142b586f0). The field numbers are **byte offsets into the
  NetGOHActor**:
  - NetGOHMovable base: FUN_1404b7fd0 -> FUN_1404f2ee0 -> FUN_1404e2320 (matrix + velocity node at +0x90, attach
    +0x190..+0x1dd).
  - FastChange (vehicle, +0x410..) and TrainData.
  - SyncData, FUN_140497f40: Health, Hogtie, BlipInfo, SlowChangeData, Visibility, ...
  - PlayerActorData (+0x5a0..+0x5a8), SlowChange and HitchData.

**Owner side (gather actor -> netobj)**: vfunc +0x18 FUN_140491070 -> **FUN_140490940(netobj, actor)**.
* Sub-gatherers: FUN_140491dc0 (+0x410 vehicle), FUN_1404924d0 (+0x3e0 driving), FUN_140494130 (+0x374),
  FUN_140492b80 (+0x428 mount), FUN_140494450 (+0x200 weapon / lasso / mount ids), **FUN_140493b60 (+0x3bc
  locomotion)**, FUN_140494320 (+0x3a0), FUN_1404f0110 (+0x460 behaviour goal / ledge), FUN_1404b9870 (+0x310).
* Inline in FUN_140490940:
  - **aim** +0x2d0..+0x300, read from the aim component motion(actor+0x38)+0xaa8 -> +8: +0x370, +0x388,
    +0x404/+0x400, +0x5b8, +0x5bc, +0x5c4, +0x5dc target, +0x5ea bit2 aiming, +0x5d6 bit6. Also motion +0xc8c.
  - **action list**: +0x451 = count, +0x454 = up to 8 indices of the non-zero ints in the behaviour inputs
    (actor+0x40)->+0x3b8 int[0x31]. It skips indices 12, 13, 22, 23 and 38, and adds 0x15 (jump) when motion +0xc6f
    is set.
  - +0x452 = motion+0xaa8->+0x80 +0x555 bit0.
  - PlayerActorData from playerInfo: +0x440, +0x441, +0x3bc bit5, +0x410->+0x14, weapon +0x110 -> FUN_14036b9c0.

**Clone side (apply netobj -> actor)**, in three places:
1. **vfunc +0x20 FUN_140496980**, every frame. Mostly vehicles, mounts and weapons:
   - sub-appliers: FUN_140495e20 (+0x200), FUN_140493320 (+0x428 mount), FUN_140494c20 (+0x374), FUN_140494ff0
     (+0x3a0), FUN_140495820 (+0x410 vehicle), FUN_140495330 (+0x3e0 driving), FUN_1404eeef0 (+0x520), FUN_1404ef6a0
     (+0x550), FUN_1404ed1b0 (+0x460), FUN_1404b93b0 (+0x310);
   - PlayerActorData -> FUN_140b1ddc0 (horse brain +0x120);
   - vfunc +0x1f0 FUN_1404f3550, and attach FUN_1404b6f10.
2. **Position is a blender, not a task.**
   - vfunc +0x138 **FUN_1404f1440** predicts pos + vel x dt and measures the error to the actor. Past threshold +
     speed (DAT_141d70d98 / +0x14c, 2.5 m by default) it snaps. Otherwise it stores a blend target (+0x130..+0x13c)
     and a correction rate (+0x140).
   - vfunc +0x140 FUN_1404f1c70 does the same for orientation: snap through target +0x10, else angular velocity
     +0x120.
   - The target interface (netobj+0x80, vt 0x141CB9720) moves the actor through the entity's own vfuncs: +0x8 get
     matrix FUN_1404b5e00; +0x10 set matrix FUN_140495c20 (character controller (actor+0x88)+0x20 matrix, or entity
     vfunc +0xb8 + FUN_1402eaa00); +0x40 / +0x48 get / set velocity FUN_1404b69a0 / FUN_1404b6ac0 (entity vfunc +0xd8 /
     +0xe0); +0x58 / +0x60 angular velocity (+0xe8 / +0xf0).
   - Same idea as MTA, and as our puppet_correction=mta.
3. **Behaviour inputs (the desire), written after the brain.** The behaviour holder update **FUN_140b0c920(holder,
   ...)** runs the active behaviour (holder+0x388, FUN_140af8bd0). Then, for **every actor every frame**, it calls
   **FUN_1404971d0(actor, holder+0x3b8 inputs, ctx)**, which returns at once unless the actor has a NetGOHActor.
   holder+0x3b8 = a 0x4f0-byte inputs block (ctor FUN_140b0a570, allocated in FUN_140b09bd0). For a clone (actor
   +0x118 bit1 clear) it writes:
   * action requests: inputs int[idx] = 1 for each synced index (the +0x454 list). Idx 2 / 0x2a ->
     **FUN_140d02120(motion+0xaa8->+0x80, on)**, the player's crouch toggle. The foot input step FUN_1403726f0 calls
     it too. It writes +0x555 bit0 and (actor+0x88)+0xb96 bit5.
   * **locomotion, FUN_140493e80 (block +0x3bc)**:
     - gait byte -> inputs +0x33c (mode 1) and motion +0xac4, with motion +0xc6e = 1;
     - speed float -> inputs +0x32c, with inputs +0x340 bit2 (mode 2) or bit1 (mode 3);
     - **crouch -> inputs +0x33e bit4**; bit5 = "move set". The owner reads crouch as (actor+0x88)+0xb40 & 0xf0 ==
       0x10;
     - +0x314 with +0x33e bit6, and +0x320;
     - heading -> motion +0xacc (+0xc6d = 1), or FUN_140cf8230(motion+0xaa8->+0x58, h);
     - locomotion component motion+0xaa8->+0x58: +0x1748 / +0x1754 / +0x17d4 / +0x240b.
   * **aim, FUN_140494a50 (block +0x2c0)**, on the aim component motion+0xaa8->+8:
     - +0x5dc target handle (+0x5e0 = 4);
     - +0x5b8 / +0x5c0 / +0x5c4 blend, +0x5ea bit2 aiming;
     - FUN_140d14930(aim, &dir +0x2d0, &+0x2d8), +0x404 / +0x400;
     - also motion +0xc8c and inputs +0x4e0 bit2.
   * mount: FUN_140493870 (+0x428).
   * behaviour goal: FUN_1404f0670 (+0x460). It writes the move-to goal into behaviour set holder+0x370
     +0xbd0..+0xc10, then runs the behaviour at set+0xab0 (vt 0x141D21F68, FUN_140af8b50). Also inputs +0x33f bits 6/7
     and the names "UNDRFIRE" / "GNA_TNT" at inputs +400.
* Cover: I found no separate cover block, and I did not trace one.
  - The +0x460 block carries ledge / climb data: character controller +0x970, +0x990, +0x9c0, +0xad8..+0xada,
    +0xa78, +0xac0.
  - The behaviour graph has remote-only conditions: IsRemoteLedgeAcquired / Climbing / Detaching,
    IsRemoteLadderDetaching, ConditionIsNetGame, "RemoteActor", "RemotePlayerOnly".
  - Cover state on clones most likely rode the behaviour goal or the action list.

**Verdict: the clone path cannot be driven as it is, but its recipe can be copied.**
* Every entry point needs a registered NetGOHActor: map DAT_142b586f8, pool DAT_142c82670, net object manager
  DAT_142c456b8, the IsLocal / ownership bits and the +0x1f0 kind. Only the net object manager creates them, on a
  create message from a session. Making them for puppets means running NetObjectManager without its transport. That
  is not worth it, and it would fight our puppet playerInfo switch, because a clone has no playerInfo and no
  MarstonBehave.
* What is usable: **hook FUN_1404971d0**. It is called for every actor right after its brain, with args (actor,
  inputs, ctx), and returns at once for non-net actors. For a puppet, write the remote's synced values there, the way
  the clone feeder does:
  - crouch: inputs +0x33e bit4 | bit5;
  - gait: +0x33c, motion +0xac4, +0xc6e = 1;
  - speed: +0x32c plus the +0x340 bits;
  - action requests: inputs int[idx] = 1;
  - aim: the aim component fields above;
  - heading: motion +0xacc, +0xc6d.
  These are the exact fields the game used for remote players. States the context switch reproduces poorly (crouch,
  gait mismatch) could then be forced from the network instead of re-derived from inputs. Not tested in game.
* Sync ids worth adding to our state: the locomotion block's 0x24 bytes (+0x3bc), the aim block (+0x2c0) and the
  action-request list. FUN_140493b60 / FUN_140490940 gather all three on the owner.

### Spawning as the remote-player kind, and the puppet cover gate (2026-11-25, read-only RE)
* goh +0xca comes from the spawn flags f in FUN_1402646f0: bit0 = f&4, bit1 = f&2, bit2 = f&1, bit3 = f&8, bit5
  always set, bit6 cleared. The build step FUN_140264b80 calls FUN_140ae3ff0(out, def, list, &id, ?, asPlayer =
  **+0xca bit0**, noPlayerInfo = **+0xca bit3**) (stack args at 0x140264be7 / 0x140264beb). Afterwards it writes:
  - actor +0x118 bit0 = +0xca bit0 ("player");
  - actor +0x118 bit1 = NOT +0xca bit3 (clear = remote clone);
  - brain events: player && !clone -> 0x2f; otherwise, only if +0xca bit1 is set (NPC, f&2) -> 0x4b; a remote
    clone gets neither.
* FUN_1402209e0 passes f = asPlayer + 3 (`LEA R9D,[RBX+3]` at 0x140220d9c). asPlayer=0 -> f=3 -> +0xca 0x26 (NPC,
  +0x118 & 3 = 2). asPlayer=1 -> f=4 -> 0x21: a real player, which **overwrites the global playerInfo**.
  The remote-player kind is f = 0xC -> +0xca = **0x29**. Three ways to get it:
  - FUN_1402209e0 with asPlayer = 9: f = 0xC. FUN_140235cd0 then gets asPlayer ^ 1 = 8, i.e. the same nonzero
    "NPC" branch as asPlayer=0. But the spawn struct +0x24 = 9 is passed to the goh vfunc 0. Not checked.
  - The game's own clone spawner, **FUN_140221c20**(out*, owner handle, unused, actorTypeIndex, variation,
    Matrix34* (3 axis rows + position row at +0x30), flags = 0xC, u64 id). It has no name argument and no net
    dependency. Remote players were spawned this way, with owner = *(DAT_142ac2ad0+0x2b8).
  - Hook FUN_1402646f0 and patch +0xca after it returns.
* What asPlayer adds in FUN_140ae3ff0, with or without noPlayerInfo: **(*(cc+0x28))+0x20 |= 0x1000** (cc =
  actor+0x88). Only with !noPlayerInfo does it also write playerInfo (+0x5e9, +0x4f8, +0x5ec, +0x1c8, +0x1c0) and
  create the +0xb8 / +0xd8 player components. Nothing else differs from an NPC (no cover, aim or melee setup there).
  On top of that come the actor +0x118 bits above.
* **The remote kind does not help cover.** Cover search FUN_14055abb0(cc, ?) has two gates:
  1. it returns unless `(cc+0xb96 & 6) != 0 || (actor+0x118 & 3) == 3`, i.e. a **local** player (player bit AND
     not-clone bit);
  2. it then resets the cover state and returns unless `(cc+0xb96 & 0x46) != 0 || cc+0xada != 0`. cc+0xb96 bit 0x40
     comes from the foot control vfunc +0x28 FUN_140372e50 (cover input, at 0x140373460) or from
     ATTACH_PLAYER_TO_COVER FUN_140ad8730 (on the actor at playerInfo+0x5ec).
  A puppet (NPC spawn) has +0x118 & 3 = 2 and fails gate 1. A remote clone has +0x118 & 3 = 1 and fails too: clones
  got cover from the network. **Fix to try: set actor +0x118 bit0** (and the 0x1000 flag) on puppets, permanently
  or around their character-controller update, so that +0x118 & 3 == 3.
* `*(*(cc+0x10)+0x38)+0xad4` is **motion +0xad4 = the actor's effective gait**, not a count of cover candidates.
  The motion update FUN_140ce95f0 sets it from motion +0xac4 (gait override, used when motion +0xc6e is set,
  actor +0x118 bit1 is clear and no weapon/mount, inv +0x894 / +0x904 == 0), else from +0xac8. FUN_14056e530's
  `> 0` test is a "moving" test next to a speed check.

### Puppets take cover (2026-11-25, puppet_player.cpp CoverSearchHook)
* The cover search FUN_14055abb0(cc, mode) returns unless (cc+0xb96 & 6) or (actor+0x118 & 3) == 3 (player bit and
  not-a-clone bit; "Spawning as the remote-player kind" above). Puppets have 2. A detour (15-byte prologue) gives a
  puppet the player bit around the search, as GroundProbeHook does around the ground probe; ATTACH_PLAYER_TO_COVER
  mode 1 in the puppet's context switch (sets cc+0xb96 |= 0x40, then searches) then takes the cover.
* Two copies, copy 1 in and out of cover every few seconds (input_probe): the puppet takes cover 0.2-0.4 s after the
  attach and leaves 50 ms after the cover tap, every cycle; seen on screen crouched behind the crate. Total delay
  behind the remote: network + the 300 ms the state has to hold + the cover move.
* Spawning puppets as the game's remote-player kind (+0xca 0x29) would not have helped: clones have +0x118 & 3 = 1.

### Spike: the game's own clone code drives a clone, in one game (2026-11-30, netclone.cpp, [debug] netclone=1)
Goal: before betting on the console game's leftover network code, run its owner -> clone path in one game, no network.
* **Clone actor**: the game's remote-player spawner FUN_140221c20(out, *(*(0x142AC2AD0)+0x2b8), 0, def 0, 0,
  Matrix34*, flags 4 | 8, id) works without a session: actor +0x118 = 01 (player, clone).
* **NetGOHActors**: FUN_140219410 takes the object from a pool (DAT_142c82670) that only exists once a session started
  (null: crash). Our own 0x7f0 bytes (16-aligned, zeroed) + the ctor **FUN_14048d250(this, desc, goh object, isClone)**
  work: it links the actor and registers it in the actor -> net object map. desc = {u64 id, u32 peer, u32 0, u16 type =
  *(u16*)0x142278EC8, u8 0}. The owner (on the local player) gets IsLocal (+0x5a |= 1) by hand.
* **Per frame**: owner vfunc +0x18 (gather, FUN_140491070) and clone vfunc +0x20 (apply) take the net object manager as
  2nd argument, only for a hash-map lookup (count +0x4d0, buckets +0x4c8): without a session a zeroed stand-in works.
  The synced blocks are copied owner -> clone (weapon +0x200, aim +0x2c0, locomotion +0x3bc, player data +0x440, action
  list +0x451); position is still our NudgePuppet beside the player.
* **Result**: no crash; the clone's effective gait (motion +0xad4) followed the player's (walk / run / sprint / stand)
  in 28 of 30 one-second samples (the 2 others mid-transition), driven by the game's own clone feeder FUN_1404971d0;
  on screen a second Marston walks beside the player.
* **Next**: the game's position blender (vfunc +0x138 / +0x140) instead of NudgePuppet; check aim, weapons, cover,
  jumps on the clone; then the sync tree's own serialise / deserialise (node vt 0x141D69DD8: +0x10 write, +0x18 read;
  field at base + node +0x20) instead of copying blocks, and the bytes over the Framework to the other game copy.
* **Position through the game's blender** (2026-11-30): the spike first teleported the clone beside the player every
  frame, so it looked glued to the player and its own locomotion never moved it. Now about 10 "received" transforms a
  second go through what the movable node does on receive (vfunc +0x180, FUN_1404f2b70), minus its first step, which
  reads the session's network clock (*(0x142C456B8)+0x1548) for the latency (taken as 0): velocity and angular
  velocity onto the actor through the target interface (obj+0x80, **vfunc +0x48 / +0x60 (iface, const float\*)**),
  then the facing blender vfunc +0x140 and position blender vfunc +0x138 (obj, latency, vec4\*, vec4\*, u32\* snap,
  matrix from vfunc +0xb0), matrix set at once on a snap; the per-frame vfunc +0x20 works the correction off.
  Result: the clone walks the player's path by itself (shifted 3 m along x), 0.3-0.4 m behind walking, 1.5-2 m
  sprinting (no latency prediction yet), facing within a few degrees.
* **No animations: the clone had no behaviour** (2026-11-30). Its brain holder (actor+0x40) existed but its active
  behaviour (+0x388) was null; the player's runs vt 0x141D26BB8. The clone feeder still wrote the gait into the motion
  (+0xac4 with +0xc6e), but nothing animated it. The ownership call (vfunc +0x38 (obj, 1, 0), what the net object
  manager does after creating a clone) did not start one. The player brain start event did: {u64 0x18, u8 clone = 1,
  u32 0x2f, u32* goh id} to the AI component (actor+0x28, FUN_140bee870) and the brain (actor+0x40, FUN_140b0e510),
  as the build step FUN_140264bb4 sends a local player. The clone then runs vt 0x141D26BB8 like the player; on a
  screenshot it is mid-stride. Animation still to be confirmed by eye. ([debug] netclone_brain_event, 0 = off;
  netclone_ownership.)
* **Still no walk animation** (2026-11-30): with the player behaviour running, the clone still slides in an idle
  pose (seen by eye). A hook on the feeder FUN_1404971d0 (after it runs) shows the clone's inputs (holder +0x3b8)
  matching the player's: direction +0x320, gait +0x33c, +0x33e = 0x28. Inputs +0x240 are zero for both (not the
  desire). One difference: inputs +0x33f is 0xc2 for the player, 0x00 for the clone, even with the +0x460 block
  (behaviour goal; its applier sets +0x33f bits 0x40 / 0x80 under conditions) copied too. Open: what turns these
  inputs into a locomotion request for a clone.
* **Why the clone slides (read-only RE, 2026-11-30).** Not tested in game.
  - **The player behaviour does nothing on a clone.** MarstonBehave (vt 0x141D26BB8, update FUN_140bb4150) clears
    two fields, then returns unless `playerInfo != 0 && playerInfo+0x5ec == this actor && playerInfo+0x5e9`. The
    brain event 0x2f gives the clone that behaviour, but it is a no-op there: the clone has no playerInfo. Everything
    the player has and the clone lacks comes from it:
    - **inputs +0x33f |= 0xc0** (only while playerInfo+0x1c8);
    - **+0x33f |= 0x02** together with the heading **+0x310**;
    - the control apply (FUN_14034e9b0 / FUN_14034e470 / control +0x138 vfunc +0x30), which writes the desire's
      **move vector**.
    - FUN_140bb3330(this+0x20, ctx, inputs+0x240, ...) and the sub-behaviour at this+0x70 (FUN_140af8b50).
    So the 0xc2 difference is a symptom.
  - **Who consumes the inputs**: the holder update **FUN_140b0ba10(holder, ?, stageBits, ...)** runs its stages in
    this order:
    1. bit8: FUN_140b09980(inputs) reset, inputs +0x33e = (x & 0xeb) | 0x20;
    2. bit11: FUN_140b0c920 = active behaviour, then the clone feeder FUN_1404971d0;
    3. bit13: **FUN_140b61910(holder+0x210, inputs, holder+0x398, ?)**, when actor+0x60 is null or alive.
    FUN_140b61910 hands the **desire = inputs+0x240** to **FUN_140ba6a80(*(holder+0x258), desire, bVar20, &out,
    ?)**, the locomotion request builder used by every actor. In desire offsets (inputs = desire + 0x240) it writes:
    - motion **+0xac8** = gait desire+0xfc (inputs +0x33c);
    - motion +0xad0 = desire+0xe8;
    - motion **+0xab0 = clamp(-desire+0x58), +0xab4 = clamp(desire+0x50)**, i.e. **inputs +0x298 / +0x290**. These are
      desire words 0x16 / 0x14: the control object's move vector +0x128 / +0x120, written by its apply FUN_140373d40;
    - motion **+0xacc** heading = desire+0xd0 (**inputs +0x310**) with +0xc6d = desire+0xff bit1 (**+0x33f bit1**);
    - motion +0xc74 = +0x33f bit5, motion +0xc60 = desire+0x101 bit6;
    - the anim side (motion+0xaa8->+0xb0) +0x224 / +0x228 / +0x22c;
    - stance: when +0x33e bit5 is set, (actor+0x88)+0xb40 nibble = +0x33e bit4.
    Gates in it:
    - if (actor+0x88)+0xb00 != 0 and **+0x33f bit6 (0x40) is clear**, it zeroes motion +0xad4 / +0xac8 / +0xacc and
      returns;
    - if cc+0x938 != 0 and +0x33f bit7 is clear, it flags `out`;
    - +0x33e bit6 makes desire+0xd4 (inputs +0x314) the speed;
    - +0x33e bit2 (with no mount or vehicle) returns early.
  - **What the clone lacks**: the clone feeder FUN_1404971d0 writes the gait, +0x33e, +0x314, +0x320 and motion
    +0xac4 / +0xc6e, but **never the move vector (inputs +0x290 / +0x294 / +0x298)**, the heading +0x310 or the +0x33f
    bits. So motion +0xab0 / +0xab4 stay 0. These are the most likely the move blend the walk cycle needs: an effective
    gait (motion +0xad4) with a zero move blend = sliding in an idle pose. On the console, either the owner's
    behaviour goal (block +0x460: move-to behaviour at set+0xab0, FUN_1404f0670 / FUN_1404971d0 second branch), or a
    step only the net object manager ran, filled them. Not found.
  - **To try (cheap)**, in the hook after FUN_1404971d0, for the clone:
    1. copy the owner's desire **inputs +0x290..+0x29c** (move vector) and **+0x310** (heading), and set **+0x33f |=
       0xc2**;
    2. if that animates, it is the whole answer. If it doesn't, copy the owner's whole desire block inputs
       +0x240..+0x350 (taken after the player's MarstonBehave ran, i.e. in the same hook on the player) to see
       whether anything else in it matters.
    Over the network, the move vector (3 floats) and the +0x33f bits would join the synced locomotion state. Drop the
    brain event 0x2f: the behaviour it installs only runs for the playerInfo actor.
* **Where it stops** (2026-11-30, hooks on the feeder FUN_1404971d0 and the request builder FUN_140ba6a80,
  [debug] netclone_desire 1 / 2 copies the player's move vector / whole desire to the clone):
  - the move vector, heading and +0x33f bits copied onto the clone's inputs do reach them (33f = c2);
  - full actor update forced for the clone (puppet_player.cpp SetFullUpdateActor): no change;
  - **the builder runs for the clone once, on its first frame, and never again**, while it runs every frame for
    the player. So the clone's brain stops running its locomotion stage (FUN_140b0ba10 stage bit13 ->
    FUN_140b61910 -> FUN_140ba6a80) after the first frame. Next: why the holder update drops that stage (its
    stage bits, the actor+0x60 alive check, or the holder update not being called at all) for the clone.
* **Found: the clone was dead** (2026-11-30, hook on the brain update FUN_140b0ba10). Its brain updates as often as
  the player's (~210 / s, ~70 with the locomotion stage bit 13), but the stage only runs the request builder when
  actor+0x60 is null or alive: the clone's health (health comp +0x20) is 100 at spawn and **0 after the first apply**
  (the clone's vfunc +0x20 applies the synced health, which the spike does not gather / copy). Kept at the player's
  health after each apply, the builder runs for the clone ~68 / s, on the ground, with the player's move vector:
  move blend and effective gait follow the player's stop / walk / sprint. Next: find the health field in the sync
  data (SyncData FUN_140497f40) and copy it instead of forcing it; then check by eye.
* **Still slides, seen by eye, with the locomotion request running** (2026-11-30). What is now established for the
  clone, each measured with a hook:
  - brain update ~210 / s with the locomotion stage ~70 / s (health kept at the player's);
  - request builder ~68 / s; motion +0xab0 / +0xab4 move blend and +0xad4 gait **equal to the player's**;
    locomotion component +0x1748 / +0x1754 / +0x17d4 equal (mostly 0 / 0 / 1 for both);
  - **motion update FUN_140ce95f0 runs ~70 / s for the clone, as for the player**;
  - AI component (actor+0x28) was missing (template_player); created like the puppets' (PreparePuppetLocomotion):
    no change; clone object +0x7e4 set: no change; actor +0x118 bit1 set (local): no change.
  - **With position updates off the clone does not move at all** (position and facing frozen while the player walks
    20 m away), local flag or not: its own locomotion never moves it.
  So the motion layer is fed and updated like the player's; what is missing is below it: the animation / move
  network that turns the motion into leg cycles and root motion (on the player driven by its behaviour, MarstonBehave,
  which is a no-op without playerInfo). Next: what drives the move network's locomotion state for a remote actor
  (the synced action list / behaviour goal on the console, or a behaviour clones should run).
* **Below the motion layer (read-only RE, 2026-11-30).** Not tested in game, and **not conclusive**. What the code
  shows, then what to measure.
  - **Not the brain.** On 2026-11-13 NPC puppets walked with real animation with **no active behaviour** (holder
    +0x388 null). They only had a desire written into FUN_140ba6a80 (see "Puppet WALK/RUN ANIMATION: SOLVED"). So the
    behaviour (MarstonBehave or another) is not what makes legs cycle. Once the desire reaches the request builder
    and the motion update, the rest is the motion's own components.
  - **The leg cycle lives in the locomotion component** (motion+0xaa8->+0x58), not on the anim side +0xb0:
    - per frame FUN_140cfbc90 -> **FUN_140cf1c60**, which **returns at once unless loco +0x15e8 (the current gait
      clip) is set**. It advances the phase **+0x1718** (0..1, fmod) / +0x1724 at rate +0x1714, with +0x1568 as the
      blend-out clip;
    - **gait selection FUN_140cf7030**: the gait is the mount's loco +0x16f4 when riding (inventory +0x8a0), else
      FUN_140cf75a0(loco, &gait, ...) works it out from the motion. On a change it loads the clip with
      **FUN_140cf16f0(loco+0x14e8, *(loco+0x20) + gait*0x80)**, which ends in +0x15e8, and stores loco +0x16f4 = gait;
    - so a missing clip-set entry at **loco+0x20 [gait*0x80]**, or +0x15e8 staying null, gives exactly "gait set,
      idle pose".
  - **Clones move by net velocity, not root motion (the "network controlled" mode).** The character controller's
    motion step **FUN_14055a620(cc, &dPos, &dRot, &vel, &angVel, dt, ?, reset)** first builds dPos / dRot from the
    anim root motion (cc +0x860.., +0x870.., +0xb48 / +0xb4c). Then, when `(actor+0x118 & 2) == 0 && (cc+0xb95 &
    1) && netobj exists`, it **replaces** them:
    - dPos = netobj **+0xd0..+0xd8** x dt and dRot = netobj **+0xa0..+0xa8** x dt, when netobj **+0x157** is set;
    - zero otherwise.
    So with position updates off a clone cannot move, by design. With +0x118 bit1 set the root motion is used, but
    there is none, because the cycle is not running.
    Also: the same function zeroes everything when `DAT_1422d9be5 && (actor+0x112 & 4) && !DAT_1422d9be6 &&
    !cc+0x840`; that global is used by about 35 functions (a cutscene / scripted freeze, most likely). And in
    FUN_140ac7520 (an actor physics update, branch actor +0x144 & 0x800) a clone is pulled to the blender's predicted
    matrix (FUN_1404f23b0) through FUN_140ae0100(actor, {7, ..., 0x83}).
  - **Remote-only anim-graph conditions** read the net object, all for ledges and climbing, none for walking:
    FUN_140cac650 (+0x547), FUN_140cacbb0 (+0x571 && !+0x57d), FUN_140cacbf0 (+0x578), FUN_140cacc20 (+0x579),
    FUN_140ca9830 (+0x272). The climb component FUN_140d31010 reads +0x571 / +0x57d too. I found no
    "RemotePlayerOnly" / "RemoteActor" path to start: those strings have no code references (data only).
  - **Candidate to try: the player components.** noPlayerInfo skips the actor +0xb8 / +0xd8 components that
    FUN_140ae3ff0 creates from the player template (FUN_140597660 on *(*(*(0x142AE0468)+0x18)+0x10) +0xb8 / +0xe8,
    vfunc +8 then +0x18). The puppets get them (puppet_player.cpp) and animate; the clone, built with flags 4 | 8,
    does not have them. Unproven link to the clip set, but cheap: create them on the clone exactly as for puppets.
  - **What to log, clone vs player** (one line each, walking):
    - loco +0x15e8, +0x1568, +0x14e8;
    - the qword at *(loco+0x20) + g*0x80 for g = 0..4;
    - loco +0x16f4 / +0x16f8, +0x1714, **+0x1718** (should cycle), +0x1998, +0x2340, +0x23e8, +0x2405;
    - actor +0xb8 / +0xd8, +0x112, +0x144, cc +0xb95.
    If +0x1718 cycles on the clone and the pose is still idle, the problem is after the locomotion component (the
    blend into the skeleton). If +0x15e8 is null or the table is empty, it is the clip set.
  - **A/B without RE:** spawn a plain NPC puppet (FUN_1402209e0 asPlayer=0) and feed it the same desire copy. If it
    walks and the clone does not, the difference is the spawn kind (flags 4 | 8: player bit, no player components).
    Spawning the clone with flags 8 alone (no player bit) is a second cheap check.
* **Leg cycle not running** (2026-11-30): the clone's locomotion component has its clip table and an idle clip
  loaded, but its gait (+0x16f4) stays 0 and its phase (+0x1718) stays 0.00, while the player's gait follows its
  movement and the phase cycles. Player components (+0xb8 / +0xd8, as for puppets) and actor +0x112 bit0 added:
  no change. The per-frame update FUN_140cfbc90 (loco vtable slot at 0x141D47A70) returns at once when loco +0x18
  is null: next run logs loco +0x18 / +0x2409 for both (code in place, not run yet). Other difference: actor +0x144
  0x00800006 (player) vs 0x00801008 (clone).
* **Found: the leg cycle was skipped because the clone was flagged dead** (2026-12-01). Hook on the locomotion
  component's update FUN_140cfbc90: ~70 / s for the player (called from 0x140CEAB16 in FUN_140ceaa40), **0 for the
  clone**. The motion update FUN_140ce95f0 calls FUN_140ceaa40 only while the actor's health component +0x150 bit
  0x40 is clear; the clone's first apply zeroed its health, the game set 0x40, and it sets it again every frame
  (restoring the number alone does not clear it). Clearing it each frame after the apply ([debug] netclone_clear_40):
  the clone's leg-cycle update runs ~75 / s like the player's, its gait clip follows the player's (idle / walk / run
  / sprint) and its phase +0x1718 cycles. Also checked and not needed: motion +0xc3c (0 player / -1 clone).
  The real fix is to sync the health (and its flags) instead of forcing them.
* **The clone animates** (2026-12-01, seen by eye): with the clone's per-frame apply (vfunc +0x20) off, its health
  is never zeroed, the dead flag never set, and the clone walks / runs with leg animation (seen by eye, with hands after the mask), driven by the game's
  clone feeder (brain inputs), the player's desire copy and the game's position blender. Apply is now off by default
  ([debug] netclone_apply=1 brings it back) until the health is synced. It had no hands: the story component mask
  (sandbox.cpp ApplyStoryComponentMask) is now set on the clone, as on puppets.
* **Over the network** (2026-12-01, [debug] netclone=2, shared/clone_state.h, fw_api v21): each game packs its
  player's state ~10 / s (transform, the brain-input move vector / heading / move bits, and the synced NetGOHActor
  blocks: 502 bytes) and sends it through the client DLL; the server stamps the sender and relays it unreliable
  sequenced; every other game spawns a clone per sender and applies the state (blocks into the clone's object, move
  inputs in the feeder hook, transform through the game's blenders). Puppets are not spawned in this mode. Two copies
  on one PC: each showed the other player as a clone, states arriving every ~80 ms, clones following their players.
  Rewritten netclone.cpp keeps only what the clone needs; the diagnostic hooks are in git history (before this commit).
* **Teleports and sliding over the network, fixed with our correction** (2026-12-01). With the game's blenders
  (latency 0, 10 / s, velocity from position differences) the clone fell 0.7-2.3 m behind (mean gap to each arriving
  state) and snapped 1-3 times every 5 s: the per-frame pull toward the blend target never ran (it lives in the actor
  physics update FUN_140ac7520 behind actor +0x144 & 0x800; setting that bit changed nothing) and the clone moved by
  the net velocity alone. Now: 20 states / s (14 / s arrive), the player's real velocity (GET_ACTOR_VELOCITY), the
  net velocity still set on the clone (its controller moves it by it), and the position corrected every frame like
  the puppets' MTA-style correction (share of the gap to the newest state extrapolated by velocity + 100 ms,
  NudgePuppet keeping the ground, warp past 3 m; [debug] netclone_game_blend=1 = the game's blenders). Two copies,
  copy 1 walking / sprinting / turning: gap mean 0.01-0.07 m, max 0.8 m, no snaps in 45 s.

## The NetGOHActor sync map (2026-12-04, docs/NETGOH_SYNC_MAP.md, [debug] synctree_dump=1)
* The sync tree is built only when a session starts (DAT_142b586f0 null before); FUN_14049a080() (no arguments)
  builds it on demand. Walked at runtime (src/game/synctree.cpp): parents are a wrapper (vt 0x141D69B28, child at
  +0x28, child +0x18 = parent) or a composite (vt 0x141D699D8, children array +0x28, u16 count +0x30);
  a leaf has its field's NetGOHActor byte offset at +0x20, its accessor at +0x28 and its encoding (bit count at
  +0x30 or +0x32, float range at +0x30 / +0x34). 264 nodes, **202 fields**; the table with encodings and the names
  known so far is docs/NETGOH_SYNC_MAP.md, the raw dump re/out/netgoh_sync_tree.txt (not in git).
* SyncData group names from FUN_140497f40: Health (+0x240 .. +0x272), Hogtie, BlipInfo, SlowChangeData /
  Visibility / Blinking. The spike missed Health, which is why the clone's apply killed it.
* The appliers (2026-12-04, read-only; docs/NETGOH_SYNC_MAP.md "How a clone applies the fields"). The decompiles
  are in build/ghidra/sync (not in git). The fields are named per block from what each applier writes.
  - **Corrections from the apply side.**
    - +0x3b0 is the component visibility mask (hands, hat, clothes).
    - +0x444 / +0x44c are the hitch, not the mount.
    - +0x5a8 is the ridden horse whose brain is driven, not a weapon.
    - +0x520 / +0x550 are the ladder and climb objects.
    - +0x4fc..+0x512 are the remote player's cover. It is applied to the controller by FUN_14056c090.
  - **Blender** (FUN_1404f1440 / FUN_1404f1c70).
    - Dead zone: max(0.01 m, netobj +0x148). The locomotion applier sets +0x148 to 0.15 m while the remote player
      stands.
    - Correction over N = max(5, fps x clamp(dt + 0.5 x error, 0.3, 1)) frames.
    - Snap at |velocity| + 2.5 m.
    - Heading: N from clamp(dt + 0.2 x angle, 0.3, 1); snap under 0.001 rad or at π/2 and above.
