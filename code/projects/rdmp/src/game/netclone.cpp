// Spike ([debug] netclone=1): can the console game's leftover network-actor code drive a remote player? One game, no
// network: the local player gets an owner NetGOHActor, a clone actor is spawned the way the game spawned remote players
// (FUN_140221c20, flags player | clone), with a clone NetGOHActor. Every frame the owner object gathers the player's
// state (its own vfunc +0x18), the synced blocks are copied owner -> clone (what the sync tree's serialise / deserialise
// would carry), and the game's clone code applies them: the behaviour-inputs feeder FUN_1404971d0 runs on its own for
// every actor with a net object; vfunc +0x20 (FUN_140496980) is called here. re/NOTES.md "Leftover network-player code".
#include "netclone.h"

#include <windows.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <malloc.h>

#include "log.h"
#include "memcheck.h"
#include "patch.h"
#include "sandbox.h"

namespace rdmp {
namespace {

constexpr uintptr_t kGohTable = 0x142C45808;     // goh handle -> goh object (16-byte slots, generation at +8)
constexpr uintptr_t kSpawnOwnerPtr = 0x142AC2AD0;  // *(+0x2b8) = the owner handle the clone spawner gets
constexpr uintptr_t kNetGohActorType = 0x142278EC8;  // u16 NetGOHActor type id
// FUN_140219410(desc*, goh object, isClone) takes the object from the NetGOHActor pool (DAT_142c82670), which only
// exists once an online session started: null here. So the memory is ours and the ctor is called directly.
constexpr uintptr_t kNetGohActorCtor = 0x14048D250;  // (this, desc*, goh object, isClone) -> this
constexpr size_t kNetGohActorSize = 0x7f0;
constexpr uintptr_t kCloneSpawn = 0x140221C20;     // (out*, owner, -, def, variation, Matrix34*, flags, id) -> out* goh

struct Desc {  // what FUN_1404f0a50 (rage net object ctor) reads
    uint64_t id = 0;     // +0x00 object id
    uint32_t peer = 0;   // +0x08 owner peer
    uint32_t unk = 0;    // +0x0c
    uint16_t type = 0;   // +0x10 type id
    uint8_t flags = 0;   // +0x12 bit0 -> +0x5a bit7
    uint8_t pad[5] = {};
};

// Synced blocks the clone feeder / appliers read (byte offsets into the NetGOHActor; re/NOTES.md):
struct Range { uint32_t from, to; const char* what; };
constexpr Range kBlocks[] = {
    {0x200, 0x210, "weapon / lasso / mount ids"},
    {0x2c0, 0x304, "aim"},
    {0x3bc, 0x3e0, "locomotion"},
    {0x440, 0x442, "player actor data"},
    {0x451, 0x45c, "action list"},
};

bool g_enabled = false;
bool g_apply = true;          // [debug] netclone_apply: call the clone's vfunc +0x20 every frame
float g_side = 3.0f;          // [debug] netclone_side_m: the clone walks this far to the player's right
uint32_t g_cloneGoh = 0;
uintptr_t g_owner = 0, g_clone = 0;
bool g_failed = false;
ULONGLONG g_readyAt = 0;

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

uint32_t SpawnClone(const Vec3& pos, float headingDeg) {
    const uintptr_t mgr = Ptr(GameAddr(kSpawnOwnerPtr));
    if (!mgr) return 0;
    const uint32_t owner = *reinterpret_cast<uint32_t*>(mgr + 0x2b8);
    const float h = headingDeg * 0.01745329f, c = std::cos(h), s = std::sin(h);
    alignas(16) float m[16] = {c, 0.0f, -s, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, s, 0.0f, c, 0.0f, pos.x, pos.y, pos.z, 1.0f};
    using SpawnFn = uint32_t* (*)(uint32_t*, uint32_t, uint64_t, uint32_t, int32_t, void*, uint32_t, uint64_t);
    uint32_t out[4] = {};
    const uint32_t* r = reinterpret_cast<SpawnFn>(GameAddr(kCloneSpawn))(out, owner, 0, 0 /* template_player */, 0, m,
                                                                          0x4 | 0x8 /* player, clone */, 0x52444D50ull);
    return r ? *r : 0;
}

uint8_t Byte(uintptr_t a) { return IsReadable(a, 1) ? *reinterpret_cast<uint8_t*>(a) : 0xff; }
uint32_t U32(uintptr_t a) { return IsReadable(a, 4) ? *reinterpret_cast<uint32_t*>(a) : 0xffffffff; }

void LogState(const char* who, uintptr_t netobj, uintptr_t actor) {
    const uintptr_t motion = Ptr(actor + 0x38), cc = Ptr(actor + 0x88);
    char loco[0x24 * 3 + 1] = {};
    for (int i = 0; i < 0x24; ++i) sprintf_s(loco + i * 3, 4, "%02x ", Byte(netobj + 0x3bc + i));
    Log("netclone: %s actor %p +0x118 %02x stance %08x gait(motion+0xad4) %u actions %u | loco %s", who,
        reinterpret_cast<void*>(actor), Byte(actor + 0x118), cc ? U32(cc + 0xb40) : 0, motion ? U32(motion + 0xad4) : 0,
        Byte(netobj + 0x451), loco);
}

}  // namespace

void LoadNetCloneConfig(const wchar_t* ini) {
    g_enabled = GetPrivateProfileIntW(L"debug", L"netclone", 0, ini) != 0;
    g_apply = GetPrivateProfileIntW(L"debug", L"netclone_apply", 1, ini) != 0;
    wchar_t b[32];
    GetPrivateProfileStringW(L"debug", L"netclone_side_m", L"3", b, 32, ini);
    g_side = static_cast<float>(_wtof(b));
}

void NetCloneFrame() {
    if (!g_enabled || g_failed || InstanceId() != 1) return;
    Vec3 pos{};
    float heading = 0.0f;
    if (!IsWorldReady() || !GetLocalPlayerState(pos, heading)) return;
    const ULONGLONG now = GetTickCount64();
    if (!g_readyAt) g_readyAt = now + 8000;  // let the world settle first
    if (now < g_readyAt) return;
    const float h = heading * 0.01745329f;
    // the player's right (a heading h faces (-sin h, -cos h))
    const Vec3 at{pos.x + std::cos(h) * g_side, pos.y, pos.z - std::sin(h) * g_side};
    if (!g_cloneGoh) {
        Log("netclone: spawning the clone actor (FUN_140221c20, flags player | clone)");
        g_cloneGoh = SpawnClone(at, heading);
        Log("netclone: clone goh 0x%08x, actor %p", g_cloneGoh, reinterpret_cast<void*>(ActorFromGohHandle(g_cloneGoh)));
        if (!g_cloneGoh) { g_failed = true; return; }
        g_clone = MakeNetObject(g_cloneGoh, 0x52444D5000000002ull, true);
        Log("netclone: clone NetGOHActor %p (vt %p)", reinterpret_cast<void*>(g_clone), reinterpret_cast<void*>(Ptr(g_clone)));
        g_owner = MakeNetObject(SandboxPlayerGoh(), 0x52444D5000000001ull, false);
        if (g_owner) *reinterpret_cast<uint8_t*>(g_owner + 0x5a) |= 1;  // IsLocal: the player owns its object
        Log("netclone: owner NetGOHActor %p (vt %p)", reinterpret_cast<void*>(g_owner), reinterpret_cast<void*>(Ptr(g_owner)));
        if (!g_clone || !g_owner) g_failed = true;
        return;
    }
    const uintptr_t cloneActor = ActorFromGohHandle(g_cloneGoh);
    const uintptr_t playerActor = ActorFromGohHandle(SandboxPlayerGoh());
    if (!cloneActor || !playerActor) return;
    // The per-frame vfuncs take the net object manager as their 2nd argument (it is only used to look entities up in
    // its hash map: count +0x4d0, buckets +0x4c8). There is none without a session: an empty stand-in.
    alignas(16) static uint8_t noManager[0x1000] = {};
    using Fn = void (*)(uintptr_t, void*);
    reinterpret_cast<Fn>(Ptr(Ptr(g_owner) + 0x18))(g_owner, noManager);  // gather: player -> owner object
    for (const Range& r : kBlocks)
        std::memcpy(reinterpret_cast<void*>(g_clone + r.from), reinterpret_cast<void*>(g_owner + r.from), r.to - r.from);
    if (g_apply) reinterpret_cast<Fn>(Ptr(Ptr(g_clone) + 0x20))(g_clone, noManager);  // the clone's per-frame apply
    NudgePuppet(g_cloneGoh, at, heading);  // position: our correction for now (the game's blender is fed on receive)
    static ULONGLONG nextLog = 0;
    if (now > nextLog) {
        nextLog = now + 1000;
        LogState("player", g_owner, playerActor);
        LogState("clone ", g_clone, cloneActor);
    }
}

}  // namespace rdmp
