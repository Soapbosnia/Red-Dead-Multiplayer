// Spike ([debug] netclone): remote players driven by the console game's leftover network-actor code instead of our
// puppets. Each game gives its local player an owner NetGOHActor; every frame the owner object gathers the player's
// state (its own vfunc +0x18). About 10 times a second that state is packed: the synced blocks of the object (what the
// sync tree would carry), what the game's clone feeder does not write (move vector, heading, move bits) and the
// transform. A remote player is a clone actor spawned the way the game spawned remote players (FUN_140221c20, flags
// player | clone) with a clone NetGOHActor: the state goes into its object, the game's clone feeder (FUN_1404971d0)
// turns it into brain inputs, and the transform goes through the game's own blenders.
//   netclone=1  one game: a clone of the local player walks its path 3 m along world x (no network)
//   netclone=2  network: the state goes to the server (shared/clone_state.h) and every other player's becomes a clone;
//               our puppets are not spawned in this mode
// How each piece was found: re/NOTES.md "Spike: the game's own clone code drives a clone".
#include "netclone.h"

#include <windows.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <malloc.h>
#include <map>

#include "log.h"
#include "memcheck.h"
#include "patch.h"
#include "puppet_player.h"
#include "sandbox.h"
#include "scriptnatives.h"

namespace rdmp {

// netclient.cpp: the client DLL's clone-state calls (fw_api v21).
bool NetSendCloneState(const uint8_t* data, int size);
int NetPollCloneState(uint64_t* sender, uint8_t* data, int maxSize);

namespace {

constexpr uintptr_t kGohTable = 0x142C45808;       // goh handle -> goh object (16-byte slots, generation at +8)
constexpr uintptr_t kSpawnOwnerPtr = 0x142AC2AD0;  // *(+0x2b8) = the owner handle the clone spawner gets
constexpr uintptr_t kNetGohActorType = 0x142278EC8;  // u16 NetGOHActor type id
// FUN_140219410(desc*, goh object, isClone) takes the object from the NetGOHActor pool (DAT_142c82670), which only
// exists once an online session started: null here. So the memory is ours and the ctor is called directly.
constexpr uintptr_t kNetGohActorCtor = 0x14048D250;  // (this, desc*, goh object, isClone) -> this
constexpr size_t kNetGohActorSize = 0x7f0;
constexpr uintptr_t kCloneSpawn = 0x140221C20;  // (out*, owner, -, def, variation, Matrix34*, flags, id) -> out* goh
constexpr uintptr_t kGameTime = 0x142314D3C;

struct Desc {  // what FUN_1404f0a50 (rage net object ctor) reads
    uint64_t id = 0;
    uint32_t peer = 0;
    uint32_t unk = 0;
    uint16_t type = 0;
    uint8_t flags = 0;
    uint8_t pad[5] = {};
};

// The synced blocks the clone feeder / appliers read (byte offsets into the NetGOHActor; re/NOTES.md).
struct Range { uint32_t from, to; };
constexpr Range kBlocks[] = {
    {0x200, 0x210},  // weapon / lasso / mount ids
    {0x2c0, 0x304},  // aim
    {0x3bc, 0x3e0},  // locomotion
    {0x440, 0x442},  // player actor data
    {0x451, 0x45c},  // action list
    {0x460, 0x5a0},  // behaviour goal / ledge
};
constexpr size_t BlocksSize() {
    size_t n = 0;
    for (const Range& r : kBlocks) n += r.to - r.from;
    return n;
}

#pragma pack(push, 1)
struct Packed {
    float pos[3];
    float heading;          // degrees
    float vel[3];
    uint8_t move[16];       // brain inputs +0x290 (the move vector)
    float moveHeading;      // inputs +0x310
    uint8_t moveBits;       // inputs +0x33f & 0xc2
    uint8_t blocks[BlocksSize()];
};
#pragma pack(pop)
static_assert(sizeof(Packed) <= 640, "fits shared/clone_state.h");

struct Clone {
    Vec3 lastPos{};         // the last received position
    Vec3 lastVel{};         // and velocity
    float lastHeading = 0.0f;
    ULONGLONG lastFrameMs = 0;
    float gapSum = 0.0f, gapMax = 0.0f;
    int gapN = 0;
    int snaps = 0;          // received states the blender snapped to (gap past its threshold), since the last log
    uint32_t goh = 0;
    uintptr_t obj = 0;
    uint8_t move[16] = {};
    float moveHeading = 0.0f;
    uint8_t moveBits = 0;
    bool haveMove = false;
    ULONGLONG lastMs = 0;
    bool failed = false;
};

int g_mode = 0;          // [debug] netclone
float g_side = 3.0f;     // [debug] netclone_side_m (mode 1)
bool g_pull = true;      // [debug] netclone_pull
bool g_gameBlend = false; // [debug] netclone_game_blend: 1 = the game's blenders (snapped and slid), 0 = our correction
int g_sendMs = 50;       // [debug] netclone_send_ms: how often the local state goes out
float g_latency = 0.1f;  // [debug] netclone_latency_ms: what the blenders predict ahead (no session clock to measure it)
uintptr_t g_owner = 0;   // the local player's NetGOHActor
uint32_t g_ownerGoh = 0;
std::map<uint64_t, Clone> g_clones;  // by sender's network id (mode 1: 0)
ULONGLONG g_readyAt = 0;

// The local player's brain inputs as its behaviour left them this frame (the feeder hook below captures them).
uint8_t g_playerMove[16] = {};
float g_playerMoveHeading = 0.0f;
uint8_t g_playerMoveBits = 0;

uintptr_t Ptr(uintptr_t a) { return IsReadable(a, 8) ? *reinterpret_cast<uintptr_t*>(a) : 0; }

uintptr_t GohObject(uint32_t handle) {
    const uintptr_t table = Ptr(GameAddr(kGohTable));
    if (!table || !handle) return 0;
    const uintptr_t slot = table + (handle & 0xffff) * 0x10;
    if (!IsReadable(slot, 0x10) || *reinterpret_cast<uint16_t*>(slot + 8) != static_cast<uint16_t>(handle >> 16)) return 0;
    return *reinterpret_cast<uintptr_t*>(slot);
}

uintptr_t MakeNetObject(uint32_t gohHandle, uint64_t id, bool clone) {
    const uintptr_t goh = GohObject(gohHandle);
    if (!goh) return 0;
    Desc d;
    d.id = id;
    d.peer = clone ? 2 : 1;
    d.type = *reinterpret_cast<uint16_t*>(GameAddr(kNetGohActorType));
    void* mem = _aligned_malloc(kNetGohActorSize, 16);  // never freed: the spike's objects live as long as the game
    if (!mem) return 0;
    std::memset(mem, 0, kNetGohActorSize);
    using CtorFn = uintptr_t (*)(void*, Desc*, uintptr_t, uint8_t);
    return reinterpret_cast<CtorFn>(GameAddr(kNetGohActorCtor))(mem, &d, goh, clone ? 1 : 0);
}

uint32_t SpawnCloneActor(const Vec3& pos, float headingDeg, uint64_t id) {
    const uintptr_t mgr = Ptr(GameAddr(kSpawnOwnerPtr));
    if (!mgr) return 0;
    const uint32_t owner = *reinterpret_cast<uint32_t*>(mgr + 0x2b8);
    const float h = headingDeg * 0.01745329f, c = std::cos(h), s = std::sin(h);
    alignas(16) float m[16] = {c, 0.0f, -s, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, s, 0.0f, c, 0.0f, pos.x, pos.y, pos.z, 1.0f};
    using SpawnFn = uint32_t* (*)(uint32_t*, uint32_t, uint64_t, uint32_t, int32_t, void*, uint32_t, uint64_t);
    uint32_t out[4] = {};
    const uint32_t* r = reinterpret_cast<SpawnFn>(GameAddr(kCloneSpawn))(out, owner, 0, 0 /* template_player */, 0, m,
                                                                          0x4 | 0x8 /* player, clone */, id);
    return r ? *r : 0;
}

// What the clone's movable node does when a transform arrives (vfunc +0x180, FUN_1404f2b70), without its first step:
// that reads the session's network clock (*(0x142C456B8)+0x1548, no session here) to work out the latency, taken as
// 0. Velocity and angular velocity go onto the actor through the target interface (obj+0x80, vfuncs +0x48 / +0x60);
// the facing blender (vfunc +0x140) and position blender (vfunc +0x138) store a target and a correction rate, which
// the per-frame update works off; a gap past the snap threshold (2.5 m) sets the matrix at once.
bool ReceiveTransform(uintptr_t obj, const float pos[4], const float quat[4], const float vel[4], const float angVel[4]) {
    using V = void (*)(uintptr_t);
    using SetVec = void (*)(uintptr_t, const float*);
    const uintptr_t iface = obj + 0x80;
    std::memcpy(reinterpret_cast<void*>(obj + 0xd0), vel, 16);
    reinterpret_cast<SetVec>(Ptr(Ptr(iface) + 0x48))(iface, reinterpret_cast<const float*>(obj + 0xd0));
    std::memcpy(reinterpret_cast<void*>(obj + 0xa0), angVel, 16);
    reinterpret_cast<SetVec>(Ptr(Ptr(iface) + 0x60))(iface, reinterpret_cast<const float*>(obj + 0xa0));
    alignas(16) uint8_t mat[0x100] = {};
    using GetMat = void (*)(uintptr_t, void*);
    reinterpret_cast<GetMat>(Ptr(Ptr(obj) + 0xb0))(obj, mat);
    alignas(16) float q[4], p[4], v[4], w[4];
    std::memcpy(q, quat, 16), std::memcpy(p, pos, 16), std::memcpy(v, vel, 16), std::memcpy(w, angVel, 16);
    uint32_t snap = 0;
    using Blend = void (*)(uintptr_t, float, float*, float*, uint32_t*, void*);
    reinterpret_cast<Blend>(Ptr(Ptr(obj) + 0x140))(obj, g_latency, q, w, &snap, mat);
    reinterpret_cast<Blend>(Ptr(Ptr(obj) + 0x138))(obj, g_latency, p, v, &snap, mat);
    if (snap & 0xff) {
        using IsX = bool (*)(uintptr_t);
        if (reinterpret_cast<IsX>(Ptr(Ptr(obj) + 0x68))(obj)) reinterpret_cast<V>(Ptr(Ptr(iface) + 0x18))(iface);
        else reinterpret_cast<GetMat>(Ptr(Ptr(iface) + 0x10))(iface, mat);
    }
    std::memcpy(reinterpret_cast<void*>(obj + 0xc0), pos, 16);   // last received position
    std::memcpy(reinterpret_cast<void*>(obj + 0x90), quat, 16);  // and orientation
    *reinterpret_cast<float*>(obj + 0xb0) = *reinterpret_cast<float*>(GameAddr(kGameTime));
    return (snap & 0xff) != 0;
}

// The clone feeder FUN_1404971d0(actor, inputs = brain holder +0x3b8, ctx), run for every actor right after its
// behaviour. For the local player: take what its behaviour left in the inputs (what a clone needs and the feeder never
// writes). For a clone: add that from its last received state (re/NOTES.md "Why the clone slides").
using FeederFn = void (*)(uintptr_t actor, uintptr_t inputs, uintptr_t ctx);
FeederFn g_feederOrig = nullptr;
constexpr uint8_t kFeederPrologue[12] = {0x40, 0x53, 0x55, 0x56, 0x41, 0x54, 0x41, 0x56, 0x48, 0x83, 0xEC, 0x60};

void FeederHook(uintptr_t actor, uintptr_t inputs, uintptr_t ctx) {
    g_feederOrig(actor, inputs, ctx);
    if (!g_mode) return;
    if (actor == ActorFromGohHandle(SandboxPlayerGoh())) {
        std::memcpy(g_playerMove, reinterpret_cast<void*>(inputs + 0x290), 16);
        std::memcpy(&g_playerMoveHeading, reinterpret_cast<void*>(inputs + 0x310), 4);
        g_playerMoveBits = *reinterpret_cast<uint8_t*>(inputs + 0x33f) & 0xc2;
        return;
    }
    for (auto& [id, c] : g_clones) {
        if (!c.goh || !c.haveMove || ActorFromGohHandle(c.goh) != actor) continue;
        std::memcpy(reinterpret_cast<void*>(inputs + 0x290), c.move, 16);
        std::memcpy(reinterpret_cast<void*>(inputs + 0x310), &c.moveHeading, 4);
        *reinterpret_cast<uint8_t*>(inputs + 0x33f) |= c.moveBits;
        return;
    }
}

// A new clone: actor, brain / AI setup like our puppets, its NetGOHActor.
bool SetUpClone(uint64_t id, Clone& c, const Vec3& pos, float heading) {
    c.goh = SpawnCloneActor(pos, heading, 0x52444D5000000000ull | (id & 0xffff));
    const uintptr_t a = ActorFromGohHandle(c.goh);
    if (!a) return false;
    AddFullUpdateActor(a);              // like puppets: the full actor update (the reduced one skips the locomotion)
    PreparePuppetLocomotion(c.goh);     // template_player actors come without the AI component (actor+0x28)
    ApplyStoryComponentMask(a, "netclone");  // hands and the rest of the outfit
    GivePlayerComponents(a);            // the player components (+0xb8 / +0xd8) a clone (spawn flag 8) is built without
    c.obj = MakeNetObject(c.goh, 0x52444D5100000000ull | (id & 0xffff), true);
    if (!c.obj) return false;
    // what the net object manager does right after creating a clone: tell it it is remote (vfunc +0x38)
    using Own = void (*)(uintptr_t, uint8_t, uint8_t);
    reinterpret_cast<Own>(Ptr(Ptr(c.obj) + 0x38))(c.obj, 1, 0);
    Log("netclone: player %llu -> clone goh 0x%08x, object %p, at (%.1f, %.1f, %.1f)", static_cast<unsigned long long>(id), c.goh,
        reinterpret_cast<void*>(c.obj), pos.x, pos.y, pos.z);
    return true;
}

// One received state onto that player's clone.
void ApplyState(uint64_t id, const Packed& st, float shiftX) {
    Clone& c = g_clones[id];
    if (c.failed) return;
    const Vec3 pos{st.pos[0] + shiftX, st.pos[1], st.pos[2]};
    if (!c.goh && !SetUpClone(id, c, pos, st.heading)) {
        c.failed = true;
        Log("netclone: player %llu: no clone (spawn failed)", static_cast<unsigned long long>(id));
        return;
    }
    if (!ActorFromGohHandle(c.goh)) return;
    const uint8_t* b = st.blocks;
    for (const Range& r : kBlocks) {
        std::memcpy(reinterpret_cast<void*>(c.obj + r.from), b, r.to - r.from);
        b += r.to - r.from;
    }
    // the locomotion feeder (FUN_140493e80) puts the locomotion blend values into the clone's locomotion component only
    // while this is set
    *reinterpret_cast<uint8_t*>(c.obj + 0x7e4) = 1;
    // the per-frame pull toward the blender's predicted matrix (FUN_1404f23b0 through a transform message, in the actor
    // physics update FUN_140ac7520) only runs while actor +0x144 bit 0x800 is set; the clone spawns without it
    // ([debug] netclone_pull)
    if (g_pull) *reinterpret_cast<uint32_t*>(ActorFromGohHandle(c.goh) + 0x144) |= 0x800;
    std::memcpy(c.move, st.move, 16);
    c.moveHeading = st.moveHeading;
    c.moveBits = st.moveBits;
    c.haveMove = true;
    c.lastMs = GetTickCount64();
    // The clone's per-frame apply (vfunc +0x20) is not called: it applies the synced health, which is not carried yet,
    // so the clone would be zeroed and flagged dead every frame (no leg animation). re/NOTES.md.
    const float h = st.heading * 0.01745329f;
    alignas(16) const float p[4] = {pos.x, pos.y, pos.z, 0.0f};
    alignas(16) const float v[4] = {st.vel[0], st.vel[1], st.vel[2], 0.0f};
    alignas(16) const float q[4] = {0.0f, std::sin(h * 0.5f), 0.0f, std::cos(h * 0.5f)};
    alignas(16) const float w[4] = {};
    // how far the clone is from the state that just arrived (before it moves toward it)
    Vec3 cp{};
    float ch = 0.0f;
    if (GetPuppetPose(c.goh, cp, ch) && c.lastMs) {
        const float gap = std::sqrt((cp.x - pos.x) * (cp.x - pos.x) + (cp.z - pos.z) * (cp.z - pos.z));
        c.gapSum += gap, c.gapN++, c.gapMax = gap > c.gapMax ? gap : c.gapMax;
    }
    c.lastPos = pos;
    c.lastVel = Vec3{st.vel[0], st.vel[1], st.vel[2]};
    c.lastHeading = st.heading;
    if (g_gameBlend) {
        if (ReceiveTransform(c.obj, p, q, v, w)) ++c.snaps;
    } else {
        // velocity only (the clone's controller moves it by the net velocity); the position is ours (CorrectClone)
        using SetVec = void (*)(uintptr_t, const float*);
        std::memcpy(reinterpret_cast<void*>(c.obj + 0xd0), v, 16);
        reinterpret_cast<SetVec>(Ptr(Ptr(c.obj + 0x80) + 0x48))(c.obj + 0x80, reinterpret_cast<const float*>(c.obj + 0xd0));
    }
}

// Our position correction for a clone (as the puppets' MTA-style one, puppet_control.cpp): every frame close a share
// of the gap to the newest state, extrapolated along its velocity; past 3 m warp. NudgePuppet keeps the controller's
// ground state.
void CorrectClone(Clone& c, ULONGLONG now) {
    if (!c.goh || !c.lastMs) return;
    const float dt = c.lastFrameMs ? (now - c.lastFrameMs) / 1000.0f : 0.016f;
    c.lastFrameMs = now;
    Vec3 cur{};
    float curHeading = 0.0f;
    if (!GetPuppetPose(c.goh, cur, curHeading)) return;
    // (a state can arrive after `now` was taken: never a negative age; and never more than half a second ahead)
    const long long ageMs = static_cast<long long>(now) - static_cast<long long>(c.lastMs);
    float ahead = (ageMs > 0 ? ageMs / 1000.0f : 0.0f) + g_latency;
    if (ahead > 0.5f) ahead = 0.5f;
    const Vec3 tgt{c.lastPos.x + c.lastVel.x * ahead, c.lastPos.y, c.lastPos.z + c.lastVel.z * ahead};
    const float ex = tgt.x - cur.x, ey = tgt.y - cur.y, ez = tgt.z - cur.z;
    const float err = std::sqrt(ex * ex + ez * ez);
    if (err > 3.0f) {
        SetPuppetTransform(c.goh, tgt, c.lastHeading);
        ++c.snaps;
        return;
    }
    float dh = c.lastHeading - curHeading;
    while (dh > 180.0f) dh -= 360.0f;
    while (dh < -180.0f) dh += 360.0f;
    if (err < 0.05f && std::fabs(ey) < 0.3f && std::fabs(dh) < 5.0f) return;
    const float k = 1.0f - std::exp(-dt / 0.1f);
    const Vec3 np{cur.x + ex * k, cur.y + (std::fabs(ey) > 0.3f ? ey * k : 0.0f), cur.z + ez * k};
    NudgePuppet(c.goh, np, curHeading + dh * k);
}

// The local player's state, packed (the owner object gathered it this frame).
void PackLocal(Packed& st, const Vec3& pos, float heading, ULONGLONG now) {
    static Vec3 lastPos{};
    static ULONGLONG lastMs = 0;
    const float dt = lastMs ? (now - lastMs) / 1000.0f : 0.0f;
    st.pos[0] = pos.x, st.pos[1] = pos.y, st.pos[2] = pos.z;
    st.heading = heading;
    // the player's own velocity as the game has it (a position difference lags and jitters with the frame times)
    float v[3] = {};
    NativeCall c;
    c.Int(0);
    const uint32_t actor = c.Call(NativeHash("GET_PLAYER_ACTOR")) ? c.ResultUint() : 0;
    NativeCall gv;
    gv.Uint(actor).Ptr(v);
    if (actor && gv.Call(NativeHash("GET_ACTOR_VELOCITY")) && gv.ResultBool()) {
        st.vel[0] = v[0], st.vel[1] = v[1], st.vel[2] = v[2];
    } else {
        st.vel[0] = dt > 0 ? (pos.x - lastPos.x) / dt : 0.0f;
        st.vel[1] = dt > 0 ? (pos.y - lastPos.y) / dt : 0.0f;
        st.vel[2] = dt > 0 ? (pos.z - lastPos.z) / dt : 0.0f;
    }
    lastPos = pos, lastMs = now;
    std::memcpy(st.move, g_playerMove, 16);
    st.moveHeading = g_playerMoveHeading;
    st.moveBits = g_playerMoveBits;
    uint8_t* b = st.blocks;
    for (const Range& r : kBlocks) {
        std::memcpy(b, reinterpret_cast<void*>(g_owner + r.from), r.to - r.from);
        b += r.to - r.from;
    }
}

}  // namespace

int NetCloneMode() { return g_mode; }
uintptr_t NetCloneOwner() { return g_owner; }

void LoadNetCloneConfig(const wchar_t* ini) {
    g_mode = static_cast<int>(GetPrivateProfileIntW(L"debug", L"netclone", 0, ini));
    wchar_t b[32];
    GetPrivateProfileStringW(L"debug", L"netclone_side_m", L"3", b, 32, ini);
    g_side = static_cast<float>(_wtof(b));
    g_gameBlend = GetPrivateProfileIntW(L"debug", L"netclone_game_blend", 0, ini) != 0;
    g_pull = GetPrivateProfileIntW(L"debug", L"netclone_pull", 1, ini) != 0;
    g_sendMs = static_cast<int>(GetPrivateProfileIntW(L"debug", L"netclone_send_ms", 50, ini));
    g_latency = static_cast<int>(GetPrivateProfileIntW(L"debug", L"netclone_latency_ms", 100, ini)) / 1000.0f;
    if (g_mode && !g_feederOrig) {
        g_feederOrig = reinterpret_cast<FeederFn>(DetourPic(GameAddr(0x1404971D0), kFeederPrologue, sizeof(kFeederPrologue),
                                                            reinterpret_cast<void*>(&FeederHook)));
        Log("netclone: mode %d, feeder hook %s", g_mode, g_feederOrig ? "installed" : "FAILED");
    }
}

void NetCloneFrame() {
    if (!g_mode || (g_mode == 1 && InstanceId() != 1)) return;
    Vec3 pos{};
    float heading = 0.0f;
    if (!IsWorldReady() || !GetLocalPlayerState(pos, heading)) return;
    const ULONGLONG now = GetTickCount64();
    if (!g_readyAt) g_readyAt = now + 8000;  // let the world settle first
    if (now < g_readyAt) return;
    // the local player's owner object (again after a respawn: a new player actor)
    if (!g_owner || g_ownerGoh != SandboxPlayerGoh()) {
        g_ownerGoh = SandboxPlayerGoh();
        g_owner = MakeNetObject(g_ownerGoh, 0x52444D5000000001ull, false);
        if (g_owner) *reinterpret_cast<uint8_t*>(g_owner + 0x5a) |= 1;  // IsLocal: the player owns its object
        Log("netclone: owner NetGOHActor %p for the local player", reinterpret_cast<void*>(g_owner));
        if (!g_owner) return;
    }
    // The per-frame vfuncs take the net object manager as their 2nd argument, only for a hash-map lookup (count
    // +0x4d0, buckets +0x4c8): there is none without a session, so an empty stand-in.
    alignas(16) static uint8_t noManager[0x1000] = {};
    using Gather = void (*)(uintptr_t, void*);
    reinterpret_cast<Gather>(Ptr(Ptr(g_owner) + 0x18))(g_owner, noManager);

    if (g_mode == 3) return;  // watch: the owner object only (synctree.cpp's field watcher reads it)
    static ULONGLONG nextSend = 0;
    if (now >= nextSend) {
        nextSend = now + g_sendMs;
        Packed st{};
        PackLocal(st, pos, heading, now);
        if (g_mode == 1) ApplyState(0, st, g_side);
        else NetSendCloneState(reinterpret_cast<const uint8_t*>(&st), static_cast<int>(sizeof(st)));
    }
    if (g_mode == 2) {
        uint64_t sender = 0;
        alignas(16) uint8_t buf[640];
        int n = 0;
        while ((n = NetPollCloneState(&sender, buf, sizeof(buf))) > 0) {
            if (n != static_cast<int>(sizeof(Packed))) continue;  // another build's layout
            ApplyState(sender, *reinterpret_cast<const Packed*>(buf), 0.0f);
        }
    }
    if (!g_gameBlend)
        for (auto& [id, c] : g_clones) CorrectClone(c, now);
    static ULONGLONG nextLog = 0;
    if (now > nextLog && !g_clones.empty()) {
        nextLog = now + 5000;
        for (auto& [id, c] : g_clones) {
            Vec3 cp{};
            float ch = 0.0f;
            GetPuppetPose(c.goh, cp, ch);
            Log("netclone: player %llu clone at (%.1f, %.1f, %.1f) h %.0f, last state %llu ms ago | 5 s: %d states, gap to the "
                "arriving state mean %.2f m max %.2f m, %d snaps",
                static_cast<unsigned long long>(id), cp.x, cp.y, cp.z, ch, static_cast<unsigned long long>(now > c.lastMs ? now - c.lastMs : 0), c.gapN,
                c.gapN ? c.gapSum / c.gapN : 0.0f, c.gapMax, c.snaps);
            c.snaps = 0, c.gapN = 0, c.gapSum = 0.0f, c.gapMax = 0.0f;
        }
    }
}

}  // namespace rdmp
