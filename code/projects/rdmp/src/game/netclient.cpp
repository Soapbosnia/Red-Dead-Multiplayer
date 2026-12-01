// MTA-style network client inside the game (rdmp.ini [net]), on the MafiaHub Framework.
//
// Everything runs on the game's main thread, once per rendered frame (AddFrameCallback): the framework client in
// rdmp_client.dll is pumped here (so client scripts run on the main thread and can call game natives directly),
// the local player's state goes up, remote states come into per-player sample buffers timed by the sender's capture
// clock, one puppet per remote player is driven (locomotion desire + per-frame pull) `interp_ms` behind the newest
// samples plus `lead_ms` prediction, and the server's blips are applied.
#include "netclient.h"
#include "netclone.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "shared/fw_api.h"
#include "shared/types.h"
#include "blips.h"
#include "host.h"
#include "locomotion.h"
#include "puppet_control.h"
#include "puppet_player.h"
#include "remote_timeline.h"
#include "vehicles.h"
#include "shared/weapons.h"
#include "shots.h"
#include "weapons.h"
#include "gameflow.h"
#include "events.h"
#include "log.h"
#include "mainthread.h"
#include "sandbox.h"
#include "uifiles.h"

namespace rdmp {
namespace {

using namespace rdmp::net;

// Main thread only (the framework client is pumped from the frame callback too). The mutex stays as a cheap guard.
std::mutex g_mutex;
std::map<uint16_t, Remote> g_remotes;
PlayerState g_local{};
bool g_localValid = false;
float g_localHealth = 100.0f;
bool g_teleportPending = false;  // framework backend: the server moved our avatar
Vec3 g_teleportTo{};
// Script blips: the replicated set, refreshed every frame from the framework client.
std::vector<fw::Blip> g_blips;
uint64_t g_localNetId = 0;

// Config
bool g_enabled = false;
char g_host[64] = "127.0.0.1";
uint16_t g_port = kDefaultPort;
char g_name[kNameLen] = "player";
uint32_t g_interpMs = 30;
float g_streamIn = 150.0f;   // remote players closer than this (m, horizontal) get an actor
float g_streamOut = 200.0f;  // ...and lose it beyond this (hysteresis)
wchar_t g_fwDir[MAX_PATH] = L"";  // folder of rdmp_client.dll + the framework runtime; default: next to rdmp.dll
char g_fwLogDir[MAX_PATH] = "";
char g_fwCacheDir[MAX_PATH] = "";

// Main-thread only
struct Puppet {
    uint32_t goh = 0;
    bool hidden = false;
    int corrections = 0;
    PuppetDrive drive;
    bool playerFailed = false;
    uint32_t mountedOn = 0;     // the horse (goh) the puppet sits on, 0 = on foot  // player control could not be set up: movement request instead
    float testHeading = 0.0f;  // [debug] puppet_player_test
    Vec3 testPos{};
    float testHeadingDeg = 0.0f;
};
bool g_puppetPlayerTest = false;
// rdmp.ini [net] puppet_mode: player (default) = the game's player code drives puppets from the remote's controller state
// (MTA's model); desire = our controller steers the remote's movement request.
bool g_puppetPlayerMode = true;
// rdmp.ini [net] lead_ms: velocity prediction (ms) that cancels the delay of the network position. -1 = auto (default):
// interp_ms + the estimated sender->us delay (both pings / 2 + one server tick, see LeadMsFor).
int g_leadMs = -1;
fw::Link g_link{};  // our ping + the server tick

// Prediction (ms) for a remote = how old its network position is when drawn: the interp buffer plus the delay from the
// sender's game frame to us. That delay = half of each side's round trip to the server + one server tick (the server
// forwards an update on its next tick) + ~2 ms polling; measured on one PC at 120 Hz: fastest transit ~11 ms = this
// model. The network library's ping reads ~10 ms even on localhost (its threads wake every 10 ms; our updates go out
// immediately), so 10 ms of each ping isn't travel time. Before the first link report: ~10 ms.
float LeadMsFor(const Remote& r) {
    if (g_leadMs >= 0) return static_cast<float>(g_leadMs);
    float delay = 10.0f;
    if (g_link.tickMs > 0.0f) {
        const float travel = (std::max(g_link.pingMs - 10, 0) + std::max(r.pingMs - 10, 0)) * 0.5f;
        delay = travel + g_link.tickMs + 2.0f;
    }
    return static_cast<float>(g_interpMs) + delay;
}
std::map<uint16_t, Puppet> g_puppetsById;
ULONGLONG g_hookHitUntil = 0;  // a hit the damage function decided: its health drop is not reported again until then


// ---- the framework client: rdmp_client.dll (C table, shared/fw_api.h), pumped once per frame ----
fw::Api g_api{};

// The game's damage function is about to apply a hit to the local player (shots.cpp): ask the client, which raises
// clientPlayerDamage (cancellable) and reports the hit to the server (playerDamage, the killer on playerWasted).
bool LocalDamageFromHook(uint32_t attackerHandle, int weapon, int zone, float damage, float health) {
    uint64_t attacker = 0;
    for (const auto& [id, pp] : g_puppetsById)
        if (attackerHandle && ActorHandleFromGohHandle(pp.goh) == attackerHandle) attacker = id;
    const float loss = damage < health ? damage : health;
    Log("damage: %.1f -> %.1f (attacker 0x%08x = player %llu, weapon %d, zone %d)", health, health - loss, attackerHandle,
        static_cast<unsigned long long>(attacker), weapon, zone);
    if (g_api.local_damage && !g_api.local_damage(attacker, weapons::Valid(weapon) ? weapon : -1, zone, loss, health - loss)) return false;
    g_hookHitUntil = GetTickCount64() + 250;
    return true;
}

// The local player fired (shots.cpp): the shot's line (their camera -> their crosshair point) goes to the others now.
void LocalShotFromHook() {
    if (!g_api.send_shot) return;
    float start[3] = {}, end[3] = {};
    LocalCamera(start[0], start[1], start[2]);
    if (AimHoldAtRemote() && AimHoldDebug()) end[0] = g_local.aimX, end[1] = g_local.aimY, end[2] = g_local.aimZ;  // [debug] steered
    else LocalAim(end[0], end[1], end[2]);
    int8_t weapon = -1;
    uint16_t ammo = 0;
    LocalWeapon(weapon, ammo);
    g_api.send_shot(weapon, start, end);
}
bool g_fwUp = false;
fw::Conn g_conn = fw::Conn::Connecting;
// We joined a server from the native menus and have not left it (the menus show the in-game entries).
bool g_session = false;
ULONGLONG g_nextStats = 0, g_nextRetry = 0;
// rdmp.ini [net] autoconnect: 1 = connect to [net] server at start and keep retrying (development); 0 (default) = the
// client's main menu (server browser) decides where to connect.
bool g_autoConnect = false;
uint32_t g_seq = 0, g_samples = 0, g_lastSentTime = 0;

void FwLog(const char* line) { Log("%s", line); }

bool FwStart() {
    wchar_t path[MAX_PATH];
    swprintf_s(path, L"%s\\rdmp_client.dll", g_fwDir);
    // Altered search path: the framework's runtime DLLs (libnode, ...) are found next to rdmp_client.dll.
    HMODULE mod = LoadLibraryExW(path, nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!mod) {
        Log("net: can't load %ls (error %lu)", path, GetLastError());
        return false;
    }
    auto getApi = reinterpret_cast<rdmp_client_get_api_fn>(GetProcAddress(mod, "rdmp_client_get_api"));
    if (!getApi || !getApi(&g_api) || g_api.version != fw::kApiVersion) {
        Log("net: rdmp_client.dll API mismatch (want v%u, got v%u): rebuild rdmp.dll and rdmp_client.dll together",
            fw::kApiVersion, g_api.version);
        return false;
    }
    if (!g_api.init(g_fwLogDir, g_fwCacheDir, GameHost())) {
        Log("net: framework client init failed");
        return false;
    }
    if (g_autoConnect) {
        Log("net: framework client up, connecting to %s:%u as \"%s\"", g_host, g_port, g_name);
        g_api.connect(g_host, g_port, g_name);
    } else {
        Log("net: framework client up; the main menu picks the server");
    }
    return true;
}

// One framework pump: our state up, server state down. Called exactly once per frame from NetFrame.
void FwStep() {
    if (!g_fwUp) return;
    HostFrame();
    const ULONGLONG now = GetTickCount64();
    {
        std::lock_guard lock(g_mutex);
        if (g_localValid && g_local.timeMs != g_lastSentTime) {  // only new frames get a new seq
            g_lastSentTime = g_local.timeMs;
            PlayerState s = g_local;
            s.seq = ++g_seq;
            g_api.set_local(&s, g_localHealth);
        }
    }
    const fw::Conn conn = g_api.update();
    if (conn != g_conn) {
        Log("net: connection %s", conn == fw::Conn::Connected ? "established" : conn == fw::Conn::Connecting ? "connecting" : "closed");
        if (g_conn == fw::Conn::Connected && conn != fw::Conn::Connected) {
            // back to limbo behind the main menu; with the native menus without a fade (sandbox.h)
            ScriptLeaveSession(!GameflowTitleMode());
            // Dropped by the server (not our Disconnect): back to the title, the world unloaded (uifiles.cpp).
            if (GameflowTitleMode() && g_session) UiFilesServerDropped();
            g_session = false;
        }
        g_conn = conn;
    }
    if (g_autoConnect && conn == fw::Conn::Disconnected && now >= g_nextRetry) {  // server down / dropped: retry every 5 s
        g_nextRetry = now + 5000;
        g_api.connect(g_host, g_port, g_name);
    }
    fw::Action action;
    while (g_api.poll_action(&action)) {
        switch (action.kind) {
        case fw::ActionKind::Spawn: ScriptSpawnPlayer(Vec3{action.a, action.b, action.c}, action.d); break;
        case fw::ActionKind::Fade: ScriptFadeCamera(action.a != 0.0f, action.b); break;
        case fw::ActionKind::CameraTarget: ScriptSetCameraTarget(); break;
        case fw::ActionKind::Control: ScriptSetPlayerControl(action.a != 0.0f); break;
        case fw::ActionKind::Health:
            ExpectLocalHealth(action.a);
            ScriptSetPlayerHealth(action.a);
            break;
        case fw::ActionKind::Kill: GameHost()->kill_local(); break;
        case fw::ActionKind::HudText: GameHost()->show_text(static_cast<int>(action.a), action.text, static_cast<int>(action.b)); break;
        case fw::ActionKind::GiveWeapon: GiveLocalWeapon(static_cast<int>(action.a), static_cast<int>(action.b), action.c != 0.0f); break;
        case fw::ActionKind::TakeWeapon: TakeLocalWeapon(static_cast<int>(action.a)); break;
        case fw::ActionKind::WeaponAmmo: SetLocalWeaponAmmo(static_cast<int>(action.a), static_cast<int>(action.b)); break;
        case fw::ActionKind::WeaponInHand: PutLocalWeaponInHand(static_cast<int>(action.a)); break;
        default: break;
        }
    }
    fw::Forced forced;
    if (g_api.poll_forced(&forced)) {
        std::lock_guard lock(g_mutex);
        g_teleportTo = Vec3{forced.x, forced.y, forced.z};
        g_teleportPending = true;
    }
    static fw::Remote remotes[kMaxPlayers * 4];
    const int n = g_api.get_remotes(remotes, static_cast<int>(std::size(remotes)));
    fw::Link link;
    g_api.get_link(&link);
    static fw::Blip blips[256];
    const int nBlips = g_api.get_blips(blips, static_cast<int>(std::size(blips)));
    const uint64_t localNetId = g_api.get_local_id();
    std::lock_guard lock(g_mutex);
    g_link = link;
    g_blips.assign(blips, blips + (nBlips > 0 ? nBlips : 0));
    g_localNetId = localNetId;
    for (int i = 0; i < n; ++i) {
        const fw::Remote& e = remotes[i];
        Remote& r = g_remotes[static_cast<uint16_t>(e.netId)];
        if (r.name != e.name) r.name = e.name;
        r.lastSeenMs = now;  // streamed to us = alive; samples only on new owner updates
        r.pingMs = e.pingMs;
        if (AddSample(r, e.s, NowMs())) ++g_samples;
    }
    if (now >= g_nextStats) {
        g_nextStats = now + 10000;
        Log("net: %s, %d remote player(s) streamed, %d blip(s), %u samples, sent %u states",
            conn == fw::Conn::Connected ? "connected" : "not connected", n, nBlips, g_samples, g_seq);
    }
}



// Sync trace ([debug] net_trace=1): CSV per game copy (rdmp_trace[_N].csv) with a shared high-resolution clock, so the
// traces of two copies on one PC can be compared (tools/sync_report.py):
//   L,t_ms,x,y,z,heading,speed,moving,desire words,C:controls(hex),H:control heading   (this copy's player, every frame)
//   R,t_ms,id,tx,ty,tz,theading,px,py,pz,pheading,err,moving,tp,pulled,transit,offset,lead (each remote: network
//     target, puppet before this frame's correction, gap to the predicted present, teleported, soft pull applied)
FILE* g_trace = nullptr;
double TraceMs() { return NowMs(); }

bool g_fwStarted = false;
// Native menus: the server picked in the browser, connected to once the world is up.
char g_joinHost[64] = "";
int g_joinPort = 0;

void NetFrame(float /*gameTime*/) {
    // Connect as soon as the world is up, even with no player yet: in script mode the player is created
    // by the server's spawnPlayer call, so waiting for one would deadlock the join.
    if (!g_fwStarted && IsWorldReady()) {
        g_fwStarted = true;
        g_fwUp = FwStart();
    }
    if (g_fwUp && g_joinHost[0] && IsWorldReady()) {
        Log("net: joining %s:%d (picked in the server browser)", g_joinHost, g_joinPort);
        g_api.browser_connect(g_joinHost, g_joinPort, "");
        g_joinHost[0] = 0;
    }

    Vec3 pos{};
    float heading = 0.0f;
    if (!GetLocalPlayerState(pos, heading) || (pos.x == 0.0f && pos.y == 0.0f && pos.z == 0.0f)) {
        FwStep();  // no player yet (or its transform is not set up): keep the connection running
        return;
    }
    const double traceT = g_trace ? TraceMs() : 0.0;

    static double lastMs = 0;
    static Vec3 lastPos{};
    static float speed = 0.0f;
    const ULONGLONG now = GetTickCount64();
    const double nowMs = NowMs();
    if (lastMs > 0 && nowMs > lastMs + 0.5) {
        const float dx = pos.x - lastPos.x, dz = pos.z - lastPos.z;
        const float inst = std::sqrt(dx * dx + dz * dz) * 1000.0f / static_cast<float>(nowMs - lastMs);
        speed = 0.8f * speed + 0.2f * inst;
    }
    lastMs = nowMs;
    lastPos = pos;

    struct View {
        uint16_t id;
        std::string name;
        Vec3 pos;
        float heading;
        bool stale;
        MoveInput input;
        uint8_t controls[PlayerState::kControlCount];
        uint64_t vehicle;  // the vehicle the server has them on (newest state), 0 = on foot
        int weapon;        // the weapon in their hand (newest state), -1 = none
        Vec3 aim;          // the world point their crosshair is on (interpolated like the position)
        WeaponState weaponState;  // their weapon state (newest)
        Vec3 shotFrom, shotTo;    // their shot line (newest): camera position -> crosshair point
        Vec3 newestPos;           // their newest position / heading
        float newestHeading;
        Vec3 vel;
        float transit;  // newest sample: arrival - sender capture time (ms; the real delay when both clocks are one PC's)
        float offset;   // sender clock -> local clock mapping in use (ms)
        float leadMs;   // prediction that cancels the network position's delay
    };
    View views[kMaxPlayers];
    int nViews = 0;
    {
        std::lock_guard lock(g_mutex);
        g_local.x = pos.x;
        g_local.y = pos.y;
        g_local.z = pos.z;
        g_local.heading = heading;
        g_local.speed = speed;
        g_local.timeMs = static_cast<uint32_t>(static_cast<uint64_t>(nowMs));
        if (!g_local.timeMs) g_local.timeMs = 1;  // 0 = "no clock"
        static uint8_t desire[kDesireSize];
        if (GetPlayerDesire(desire, nullptr)) g_local.input = MoveInputFromDesire(desire);
        PlayerControls controls;
        g_local.vehicle = LocalVehicle();
        LocalWeapon(g_local.weapon, g_local.ammo);
        LocalAim(g_local.aimX, g_local.aimY, g_local.aimZ);
        LocalCamera(g_local.camX, g_local.camY, g_local.camZ);
        {
            WeaponState ws;
            LocalWeaponState(ws);
            g_local.aimState = ws.aimState, g_local.weaponFlags = ws.flags, g_local.readyTicks = ws.readyTicks;
            g_local.shots = ws.shots, g_local.clip = ws.clip;
        }
        if (CaptureLocalControls(controls)) {
            // A button press is reported for at least kMinPressMs: the state goes out at the network rate, and a tap
            // (a punch, a jump) between two sends would never reach the others (MTA sends keys on change for this).
            constexpr double kMinPressMs = 120.0;
            static double pressedAt[kInputCount] = {};
            static uint8_t held[kInputCount] = {};
            for (int id = 0; id < kInputCount; ++id) {
                const bool analog = id == 0x11 || id == 0x12;  // the stick: as it is
                if (analog || controls.value[id]) {
                    held[id] = controls.value[id];
                    pressedAt[id] = nowMs;
                } else if (nowMs - pressedAt[id] >= kMinPressMs) {
                    held[id] = 0;
                }
                g_local.controls[id] = held[id];
            }
        }
        if (AimHoldDebug()) {  // [debug] aim_hold: others see this copy aim at a test point 20 m away (weapons.h)
            g_local.controls[0x19] = 0xff;
            AimHoldPoint(pos, static_cast<double>(nowMs), g_local.aimX, g_local.aimY, g_local.aimZ);
            if (AimHoldAtRemote()) {
                for (const auto& [id, rr] : g_remotes) {
                    if (rr.samples.empty()) continue;
                    const PlayerState& o = rr.samples.back().s;
                    g_local.aimX = o.x, g_local.aimY = o.y + 1.1f, g_local.aimZ = o.z;
                    SetDebugShotTarget(true, g_local.aimX, g_local.aimY, g_local.aimZ);
                    FaceLocalPlayerAt(pos, Vec3{o.x, o.y, o.z});  // [debug] and really faces them (melee targeting)
                    break;
                }
            }
        }
        float health = 0.0f;
        if (GetLocalPlayerHealth(health)) {
            g_localHealth = health;
            // Damage: the local player's own game decided it (a remote's puppet shot them here, a fall, ...). Who did it:
            // the remote whose puppet is the game's last attacker.
            LocalHit hit;
            if (PollLocalHit(health, hit) && GetTickCount64() > g_hookHitUntil) {
                // A drop the damage function did not decide (fall, fire, drowning): reported as it is; it already landed,
                // so a script's cancel puts the health back (and a lethal one cannot be undone).
                uint64_t attacker = 0;
                for (const auto& [id, pp] : g_puppetsById)
                    if (hit.attacker && pp.goh == hit.attacker) attacker = id;
                Log("damage (no hit): %.1f -> %.1f (attacker player %llu, weapon %d)", hit.before, hit.health,
                    static_cast<unsigned long long>(attacker), hit.weapon);
                if (g_api.local_damage && !g_api.local_damage(attacker, hit.weapon, hit.bodyPart, hit.loss, hit.health) && hit.health > 0.0f) {
                    ScriptSetPlayerHealth(hit.before);
                    g_localHealth = hit.before;
                    PollLocalHit(hit.before, hit);  // re-baseline at the restored health
                }
            }
        }
        g_localValid = true;
        if (g_trace) {
            fprintf(g_trace, "L,%.2f,%.3f,%.3f,%.3f,%.2f,%.3f,%d,", traceT, pos.x, pos.y, pos.z, heading, speed, (g_local.input.gait & 0x0f) ? 1 : 0);
            const uint32_t* w = reinterpret_cast<const uint32_t*>(desire);  // raw desire: every non-zero word (idx:hex)
            for (int i = 0; i < kDesireWords; ++i)
                if (w[i]) fprintf(g_trace, "%02x:%08x ", i, w[i]);
            // controller state (30 input values) and the control heading, for replays in player mode
            fprintf(g_trace, ",C:");
            for (uint8_t c : g_local.controls) fprintf(g_trace, "%02x", c);
            fprintf(g_trace, ",H:%.4f\n", controls.valid ? controls.heading : 0.0f);
        }

        if (g_teleportPending) {  // server override of our position (framework backend)
            g_teleportPending = false;
            TeleportLocalPlayer(g_teleportTo, heading);
            Log("net: server teleported us to (%.2f, %.2f, %.2f)", g_teleportTo.x, g_teleportTo.y, g_teleportTo.z);
        }
        const double renderT = nowMs - static_cast<double>(g_interpMs);
        for (auto it = g_remotes.begin(); it != g_remotes.end() && nViews < kMaxPlayers;) {
            Remote& r = it->second;
            const bool stale = now - r.lastSeenMs > 3000;
            // sender clock -> ours: follow the fastest recent transit (eased, so the timeline never jumps)
            const double target = OffsetMin(r);
            if (!r.haveOffset || r.transit.empty()) r.offset = target;
            else r.offset += (target - r.offset) * 0.02;
            r.haveOffset = !r.transit.empty();
            View& v = views[nViews];
            if (Interpolate(r.samples, renderT - r.offset, v.pos, v.heading, v.input, v.controls, v.vel, &v.aim)) {
                v.id = it->first;
                v.name = r.name;
                v.stale = stale;
                v.transit = r.samples.empty() ? -1.0f : static_cast<float>(r.samples.back().arrival - r.samples.back().t);
                v.offset = static_cast<float>(r.offset);
                v.leadMs = LeadMsFor(r);
                v.vehicle = r.samples.empty() ? 0 : r.samples.back().s.vehicle;
                v.weapon = r.samples.empty() ? -1 : r.samples.back().s.weapon;
                if (!r.samples.empty()) {
                    const PlayerState& n = r.samples.back().s;
                    v.weaponState = WeaponState{n.aimState, n.weaponFlags, n.readyTicks, n.shots, n.clip};
                    v.shotFrom = Vec3{n.camX, n.camY, n.camZ};
                    v.newestPos = Vec3{n.x, n.y, n.z};
                    v.newestHeading = n.heading;
                    if (SyncProbeOn()) {  // [debug] sync_probe: the newest received state, same clock ticks as SP L / SP P
                        static std::map<uint16_t, ULONGLONG> lastTick;
                        const ULONGLONG tick = GetTickCount64() / 100;
                        if (lastTick[it->first] != tick) {
                            lastTick[it->first] = tick;
                            Log("SP N %llu pos %.3f %.3f %.3f h %.1f age %.0f", tick, n.x, n.y, n.z, n.heading, nowMs - r.samples.back().arrival);
                        }
                    }
                    v.shotTo = Vec3{n.aimX, n.aimY, n.aimZ};
                }
                ++nViews;
            }
            ++it;
        }
    }
    FwStep();  // hand the new local state to the network now, take the server's
    VehiclesFrame(g_api, pos, nowMs, g_interpMs, static_cast<float>(g_interpMs) + 20.0f);

    // Script blips: reconcile the engine's blips with the server's set. An attached blip follows the live position
    // of its element when we have it (the local player, or a remote player's interpolated position), else the
    // server's copy of the target's position (a remote beyond our stream range).
    {
        static std::vector<WantedBlip> wanted;
        uint64_t localNetId = 0;
        {
            std::lock_guard lock(g_mutex);
            wanted.clear();
            wanted.reserve(g_blips.size());
            for (const fw::Blip& b : g_blips) {
                WantedBlip w;
                w.id = b.netId;
                w.pos = Vec3{b.x, b.y, b.z};
                w.attachedTo = b.attachedTo;
                w.icon = b.icon;
                w.rgba = b.rgba;
                w.scale = b.scale;
                w.maxDistance = b.maxDistance;
                w.priority = b.priority;
                w.flags = b.flags;
                wanted.push_back(w);
            }
            localNetId = g_localNetId;
        }
        struct Resolver {
            uint64_t localId;
            Vec3 localPos;
            const View* views;
            int count;
        } res{localNetId, pos, views, nViews};
        ApplyBlips(wanted.data(), static_cast<int>(wanted.size()),
                   [](uint64_t netId, Vec3& out, void* user) -> bool {
                       const auto* r = static_cast<const Resolver*>(user);
                       if (r->localId && netId == r->localId) {
                           out = r->localPos;
                           return true;
                       }
                       for (int i = 0; i < r->count; ++i) {
                           if (r->views[i].id == static_cast<uint16_t>(netId) && !r->views[i].stale) {
                               // where the remote is drawn: its puppet when it has one, else the network position
                               const auto pit = g_puppetsById.find(r->views[i].id);
                               if (pit != g_puppetsById.end() && pit->second.goh && !pit->second.hidden &&
                                   GetPuppetPosition(pit->second.goh, out))
                                   return true;
                               out = r->views[i].pos;
                               return true;
                           }
                       }
                       return false;
                   },
                   &res);
    }

    for (int i = 0; i < nViews; ++i) {
        const View& v = views[i];
        Puppet& p = g_puppetsById[v.id];
        // Distance streaming (MTA-style): a remote player only has an actor while within stream_in m of us (horizontal);
        // beyond stream_out m (or timed out) the actor is released (goh kept, re-activated when back in range).
        const float sdx = v.pos.x - pos.x, sdz = v.pos.z - pos.z;
        const float dist = std::sqrt(sdx * sdx + sdz * sdz);
        if (v.stale || (p.goh && !p.hidden && dist > g_streamOut)) {
            if (p.goh && !p.hidden) {
                DetachPlayerControl(p.goh);
                StreamOutPuppet(p.goh);
                ForgetPuppetWeapon(p.goh);
                p.hidden = true;
                Log("net: player %u \"%s\" streamed out (%s, %.0f m)", v.id, v.name.c_str(), v.stale ? "timed out" : "far", dist);
            }
            continue;
        }
        if (dist > g_streamIn && (!p.goh || p.hidden)) continue;  // out of range: no actor
        if (!p.goh && NetCloneMode() == 2) continue;  // netclone spike: remote players are the game's clones instead
        if (!p.goh) {
            p.goh = SpawnRemotePuppet(v.pos, v.heading, v.name.c_str());
            Log("net: player %u \"%s\" -> puppet goh 0x%08x at (%.2f, %.2f, %.2f), %.0f m away", v.id, v.name.c_str(), p.goh,
                v.pos.x, v.pos.y, v.pos.z, dist);
            if (!p.goh) continue;
        } else if (p.hidden) {
            if (!StreamInPuppet(p.goh, v.pos, v.heading)) continue;
            Log("net: player %u \"%s\" streamed in (%.0f m)", v.id, v.name.c_str(), dist);
        }
        p.hidden = false;
        SyncPuppetWeapon(p.goh, v.weapon);
        SyncPuppetWeaponState(p.goh, v.weapon, v.weaponState, v.shotFrom, v.shotTo);
        SyncPuppetAim(p.goh, v.aim, v.pos, v.heading, v.weaponState.aimState != 0);
        // On a horse: the horse carries the puppet (no player control, no corrections of its own).
        if (const uint32_t horse = v.vehicle ? VehicleGoh(v.vehicle) : 0) {
            if (p.mountedOn != horse) {
                DetachPlayerControl(p.goh);
                if (const uintptr_t a = ActorFromGohHandle(p.goh)) ClearPuppetDesire(a);
                MountActor(p.goh, horse);
                p.mountedOn = horse;
                Log("net: player %u mounts horse goh 0x%08x", v.id, horse);
            }
            continue;
        }
        if (p.mountedOn) {
            DismountActor(p.goh);
            p.mountedOn = 0;
            p.drive = PuppetDrive{};
            Log("net: player %u dismounts", v.id);
        }
        if (g_puppetPlayerTest) {
            // [debug] puppet_player_test: the puppet is driven by the game's player code from a fixed input pattern
            // (8 s loop: 3 s stick forward, 1 s nothing, the 0x18 input pressed for 0.2 s, rest), no network input.
            if (!HasPlayerControl(p.goh)) {
                if (!AttachPlayerControl(p.goh)) continue;
                // 6 m in front of the local player, so the test is in view
                const float hr = heading * 0.01745329f;
                SetPuppetTransform(p.goh, Vec3{pos.x - std::sin(hr) * 6.0f, pos.y + 0.3f, pos.z - std::cos(hr) * 6.0f}, heading + 90.0f);
            }
            PlayerControls c;
            c.valid = true;
            c.value[0x11] = c.value[0x12] = 0x7f;
            const double t = std::fmod(nowMs / 1000.0, 8.0);
            if (t < 3.0) c.value[0x12] = 0x00;            // stick forward
            if (t >= 4.0 && t < 4.2) c.value[0x18] = 0xff;  // jump / sprint input
            if (t >= 5.0 && t < 7.0) c.value[0x12] = 0x00, c.value[0x18] = (std::fmod(t, 0.4) < 0.2) ? 0xff : 0;  // tapped: sprint
            // walk across the local player's view, back the other way every second loop
            const bool back = static_cast<int64_t>(nowMs / 8000.0) % 2 != 0;
            c.heading = std::fmod(heading * 0.01745329f + 3.14159265f + (back ? -1.5707963f : 1.5707963f) + 6.2831853f, 6.2831853f);
            SetPlayerControls(p.goh, c);
            continue;
        }
        PuppetTarget target;
        target.pos = v.pos;
        target.vel = v.vel;
        target.heading = v.heading;
        target.leadMs = v.leadMs;
        target.input = v.input;
        target.newestPos = v.newestPos;
        target.newestHeading = v.newestHeading;
        target.haveNewest = true;
        if (g_puppetPlayerMode) {
            // MTA-style: the game's own player code moves the puppet from the remote's controller state
            if (!HasPlayerControl(p.goh) && !p.playerFailed) {
                p.playerFailed = !AttachPlayerControl(p.goh);
                if (p.playerFailed) Log("net: player %u: no player control, falling back to the movement request", v.id);
            }
            if (HasPlayerControl(p.goh)) {
                PlayerControls c;
                std::memcpy(c.value, v.controls, sizeof(c.value));
                c.heading = v.input.heading;
                c.gait = v.input.gait & 0x0f;
                c.valid = true;
                SetPlayerControls(p.goh, c);
                target.playerDriven = true;
            }
        }
        const PuppetDriveResult d = DrivePuppet(p.goh, p.drive, target, nowMs);
        if (d.teleported && d.err >= 0.0f && ++p.corrections <= 20)
            Log("net: player %u drift %.2f m (%s) -> teleport", v.id, d.err, d.moving ? "moving" : "idle");
        if (g_trace)
            fprintf(g_trace, "R,%.2f,%u,%.3f,%.3f,%.3f,%.2f,%.3f,%.3f,%.3f,%.2f,%.3f,%d,%d,%d,%.2f,%.2f,%.1f\n", traceT, v.id, v.pos.x,
                    v.pos.y, v.pos.z, v.heading, d.cur.x, d.cur.y, d.cur.z, d.curHeading, d.err, d.moving ? 1 : 0,
                    d.teleported ? 1 : 0, d.corrected ? 1 : 0, v.transit, v.offset, v.leadMs);
    }
    // Shots the others fired, each from its shooter's puppet along their line, as they arrive (MTA's bullet sync).
    if (g_api.poll_shot) {
        fw::Shot shot;
        while (g_api.poll_shot(&shot)) {
            const auto pit = g_puppetsById.find(static_cast<uint16_t>(shot.shooter));
            if (pit == g_puppetsById.end() || !pit->second.goh) continue;
            FirePuppetShot(pit->second.goh, Vec3{shot.start[0], shot.start[1], shot.start[2]}, Vec3{shot.end[0], shot.end[1], shot.end[2]});
        }
    }
    PuppetPlayerFrame();
    WeaponsFrame();
    if (g_trace) fflush(g_trace);  // test runs end by killing the game
}

}  // namespace

void StartNetClient(const wchar_t* ini) {
    g_enabled = GetPrivateProfileIntW(L"net", L"enabled", 0, ini) != 0;
    if (!g_enabled) return;
    wchar_t w[64];
    GetPrivateProfileStringW(L"net", L"server", L"127.0.0.1", w, 64, ini);
    WideCharToMultiByte(CP_UTF8, 0, w, -1, g_host, sizeof(g_host), nullptr, nullptr);
    g_port = static_cast<uint16_t>(GetPrivateProfileIntW(L"net", L"port", kDefaultPort, ini));
    GetPrivateProfileStringW(L"net", L"name", L"player", w, 64, ini);
    // RDMP.exe --name X overrides the ini; extra game copies (--instance N) get the instance number appended.
    if (GetEnvironmentVariableW(L"RDMP_NAME", w, 64) == 0 && InstanceId() > 1) {
        const size_t len = wcslen(w);
        swprintf_s(w + len, 64 - len, L"%d", InstanceId());
    }
    WideCharToMultiByte(CP_UTF8, 0, w, -1, g_name, sizeof(g_name), nullptr, nullptr);
    g_name[kNameLen - 1] = '\0';
    g_autoConnect = GetPrivateProfileIntW(L"net", L"autoconnect", 0, ini) != 0;
    // RDMP.exe --connect host[:port] (development, links): straight to that server instead of the main menu.
    if (GetEnvironmentVariableW(L"RDMP_CONNECT", w, 64) > 0 && w[0]) {
        wchar_t* colon = wcsrchr(w, L':');
        if (colon) {
            g_port = static_cast<uint16_t>(_wtoi(colon + 1));
            *colon = 0;
        }
        WideCharToMultiByte(CP_UTF8, 0, w, -1, g_host, sizeof(g_host), nullptr, nullptr);
        g_autoConnect = true;
    }
    g_interpMs = GetPrivateProfileIntW(L"net", L"interp_ms", 30, ini);
    g_streamIn = static_cast<float>(GetPrivateProfileIntW(L"net", L"stream_in", 150, ini));
    g_streamOut = static_cast<float>(GetPrivateProfileIntW(L"net", L"stream_out", 200, ini));
    if (g_streamOut < g_streamIn) g_streamOut = g_streamIn;
    LoadPuppetControlConfig(ini);
    LoadVehicleConfig(ini);
    g_puppetPlayerTest = GetPrivateProfileIntW(L"debug", L"puppet_player_test", 0, ini) != 0;
    InitWeapons(ini);
    SetLocalDamageHandler(&LocalDamageFromHook);
    SetLocalShotHandler(&LocalShotFromHook);
    GetPrivateProfileStringW(L"net", L"puppet_mode", L"player", w, 64, ini);
    g_puppetPlayerMode = _wcsicmp(w, L"desire") != 0;
    GetPrivateProfileStringW(L"net", L"lead_ms", L"auto", w, 64, ini);
    g_leadMs = (_wcsicmp(w, L"auto") == 0 || !*w) ? -1 : _wtoi(w);
    // Everything lives next to rdmp.ini / rdmp.dll (the build's bin folder): the client DLL and framework runtime,
    // the framework's logs (logs\) and the resources it downloads from servers (cache\). [net] fw_dir overrides
    // the DLL folder only.
    wchar_t binDir[MAX_PATH];
    wcscpy_s(binDir, ini);
    if (wchar_t* slash = wcsrchr(binDir, L'\\')) *slash = L'\0';
    GetPrivateProfileStringW(L"net", L"fw_dir", binDir, g_fwDir, MAX_PATH, ini);
    if (!g_fwDir[0]) wcscpy_s(g_fwDir, binDir);
    wchar_t sub[MAX_PATH];
    swprintf_s(sub, L"%s\\logs", binDir);
    WideCharToMultiByte(CP_UTF8, 0, sub, -1, g_fwLogDir, sizeof(g_fwLogDir), nullptr, nullptr);
    swprintf_s(sub, L"%s\\cache", binDir);
    WideCharToMultiByte(CP_UTF8, 0, sub, -1, g_fwCacheDir, sizeof(g_fwCacheDir), nullptr, nullptr);
    if (GetPrivateProfileIntW(L"debug", L"net_trace", 0, ini)) {
        wchar_t tracePath[MAX_PATH];
        wcscpy_s(tracePath, ini);
        if (wchar_t* slash = wcsrchr(tracePath, L'\\')) {
            wchar_t name[40];
            if (InstanceId() > 1) swprintf_s(name, L"rdmp_trace_%d.csv", InstanceId());
            else wcscpy_s(name, L"rdmp_trace.csv");
            wcscpy_s(slash + 1, MAX_PATH - (slash + 1 - tracePath), name);
        }
        g_trace = _wfsopen(tracePath, L"wN", _SH_DENYWR);
        Log("net: sync trace %s", g_trace ? "on" : "FAILED to open");
    }
    AddFrameCallback(&NetFrame);  // starts the framework client once the world is ready
    Log("net: enabled (server %s:%u, name \"%s\", client %ls, interp %u ms, stream in %.0f / out %.0f m)", g_host, g_port,
        g_name, g_fwDir, g_interpMs, g_streamIn, g_streamOut);
}

void NetTitleFrame() {
    if (!g_fwStarted) {
        g_fwStarted = true;
        g_fwUp = FwStart();
        Log("net: framework client started on the front end: %s", g_fwUp ? "ok" : "FAILED");
    }
    if (g_fwUp) g_api.update();
}

void NetBrowserRefresh(const char* list) {
    if (g_fwUp) g_api.browser_refresh(list);
}

int NetBrowserPoll(NetServer* out, int max) {
    if (!g_fwUp) return 0;
    fw::BrowserServer buf[32];
    const int n = g_api.browser_poll(buf, max < 32 ? max : 32);
    for (int i = 0; i < n; ++i) {
        NetServer& o = out[i];
        const fw::BrowserServer& b = buf[i];
        strcpy_s(o.list, b.list);
        strcpy_s(o.host, b.host);
        strcpy_s(o.name, b.name);
        o.port = b.port, o.online = b.online, o.players = b.players, o.maxPlayers = b.maxPlayers;
        o.password = b.password, o.pingMs = b.pingMs, o.favorite = b.favorite;
    }
    return n;
}

void NetBrowserFavorite(const char* host, int port, const char* name, bool add) {
    if (g_fwUp) g_api.browser_favorite(host, port, name, add ? 1 : 0);
}

void NetDisconnect() {
    g_session = false;
    g_joinHost[0] = 0;
    if (!g_fwUp) return;
    Log("net: disconnecting (pause menu)");
    g_api.disconnect();
}

bool NetOnServer() { return g_session; }

void NetWorldUnloaded() {
    g_remotes.clear();
    g_puppetsById.clear();
    g_blips.clear();
    VehiclesForget();
    BlipsForget();
    Log("net: world unloaded - puppets, horses and blips forgotten");
}

void NetShutdown() {
    if (!g_fwUp) return;
    g_fwUp = false;
    Log("net: shutting the framework client down (game loop ended)");
    g_api.shutdown();
    Log("net: framework client shut down");
}

bool NetGetSettings(NetSettings* out) {
    if (!g_fwUp || !out) return false;
    fw::Settings s;
    g_api.get_settings(&s);
    strcpy_s(out->nickname, s.nickname);
    out->nametags = s.nametags, out->nametagDistance = s.nametagDistance, out->chat = s.chat;
    return true;
}

void NetSetSettings(const NetSettings& in) {
    if (!g_fwUp) return;
    fw::Settings s;
    strcpy_s(s.nickname, in.nickname);
    s.nametags = in.nametags, s.nametagDistance = in.nametagDistance, s.chat = in.chat;
    g_api.set_settings(&s);
}

void NetBrowserJoin(const char* host, int port) {
    g_session = true;
    strcpy_s(g_joinHost, host);
    g_joinPort = port;
    GameflowRequestWorldLoad();
    Log("net: join %s:%d requested from the server browser", host, port);
}

bool RemotePuppetPosition(unsigned long long netId, float out[3]) {
    const auto it = g_puppetsById.find(static_cast<uint16_t>(netId));
    if (it == g_puppetsById.end() || !it->second.goh || it->second.hidden) return false;
    Vec3 p{};
    if (!GetPuppetPosition(it->second.goh, p)) return false;
    out[0] = p.x, out[1] = p.y, out[2] = p.z;
    return true;
}

// netclone spike (netclone.cpp), network mode: the local player's clone state out, the others' in (fw_api v21).
bool NetSendCloneState(const uint8_t* data, int size) {
    if (!g_api.send_clone_state) return false;
    g_api.send_clone_state(data, size);
    return true;
}
int NetPollCloneState(uint64_t* sender, uint8_t* data, int maxSize) {
    if (!g_api.poll_clone_state) return 0;
    static fw::CloneState st;
    if (!g_api.poll_clone_state(&st)) return 0;
    if (st.size <= 0 || st.size > maxSize) return -1;
    *sender = st.sender;
    std::memcpy(data, st.data, st.size);
    return st.size;
}


}  // namespace rdmp
