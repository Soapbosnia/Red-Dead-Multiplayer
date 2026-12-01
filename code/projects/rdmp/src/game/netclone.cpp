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
#include <intrin.h>
#include <malloc.h>

#include "log.h"
#include "memcheck.h"
#include "patch.h"
#include "puppet_player.h"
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
    {0x460, 0x5a0, "behaviour goal / ledge / move flags (inputs +0x33f bits 0x40 / 0x80 on the clone)"},
};

bool g_enabled = false;
// [debug] netclone_apply: call the clone's vfunc +0x20 every frame. Off by default: it applies the synced health, which
// the spike does not carry, so the clone is zeroed and flagged dead every frame (no leg animation).
bool g_apply = false;
float g_side = 3.0f;
float g_quatSign = 1.0f;
bool g_ownership = true;      // [debug] netclone_ownership
bool g_playerComponents = true;  // [debug] netclone_player_components
bool g_clear40 = true;           // [debug] netclone_clear_40
bool g_copyC3c = true;           // [debug] netclone_c3c
bool g_bit112 = true;            // [debug] netclone_112
bool g_set7e4 = true;         // [debug] netclone_7e4
bool g_local = false;         // [debug] netclone_local: set the clone's actor +0x118 bit1 (simulated locally, like puppets)
bool g_sendPos = true;        // [debug] netclone_pos: 0 = no position updates (the clone moves only by its own locomotion)
int g_brainEvent = 0;         // [debug] netclone_brain_event (0x2f installs MarstonBehave, a no-op on a clone)      // [debug] netclone_quat_sign: which way the heading turns the orientation quaternion          // [debug] netclone_side_m: the clone walks this far to the player's right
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

// What the clone's movable node does when a transform arrives (vfunc +0x180, FUN_1404f2b70), without its first step:
// that reads the session's network clock (*(0x142C456B8)+0x1548, no session here) to work out the latency, taken as
// 0. Velocity and angular velocity go onto the actor through the target interface (obj+0x80, vfuncs +0x48 / +0x60);
// the facing blender (vfunc +0x140) and position blender (vfunc +0x138) store a target and a correction rate, which
// the per-frame update (vfunc +0x20) works off; a gap past the snap threshold (2.5 m) sets the matrix at once.
void ReceiveTransform(uintptr_t obj, const float pos[4], const float quat[4], const float vel[4], const float angVel[4]) {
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
    reinterpret_cast<Blend>(Ptr(Ptr(obj) + 0x140))(obj, 0.0f, q, w, &snap, mat);
    reinterpret_cast<Blend>(Ptr(Ptr(obj) + 0x138))(obj, 0.0f, p, v, &snap, mat);
    if (snap & 0xff) {
        using IsX = bool (*)(uintptr_t);
        if (reinterpret_cast<IsX>(Ptr(Ptr(obj) + 0x68))(obj)) reinterpret_cast<V>(Ptr(Ptr(iface) + 0x18))(iface);
        else reinterpret_cast<GetMat>(Ptr(Ptr(iface) + 0x10))(iface, mat);
    }
    std::memcpy(reinterpret_cast<void*>(obj + 0xc0), pos, 16);   // last received position
    std::memcpy(reinterpret_cast<void*>(obj + 0x90), quat, 16);  // and orientation
    *reinterpret_cast<float*>(obj + 0xb0) = *reinterpret_cast<float*>(GameAddr(0x142314D3C));  // received at (game time)
}

// [debug] diagnosis: the clone feeder FUN_1404971d0(actor, inputs = brain holder +0x3b8, ctx), called for every actor
// right after its behaviour; logs the clone's inputs as the feeder leaves them.
using FeederFn = void (*)(uintptr_t actor, uintptr_t inputs, uintptr_t ctx);
FeederFn g_feederOrig = nullptr;
constexpr uint8_t kFeederPrologue[12] = {0x40, 0x53, 0x55, 0x56, 0x41, 0x54, 0x41, 0x56, 0x48, 0x83, 0xEC, 0x60};

// The player's desire as its behaviour left it this frame (taken in the hook below, when the feeder runs for the player):
// what a clone needs and the game's clone feeder never writes (re/NOTES.md "Why the clone slides").
alignas(16) uint8_t g_playerDesire[0x110] = {};  // inputs +0x240 .. +0x350
bool g_haveDesire = false;
uintptr_t g_cloneInputs = 0, g_playerInputs = 0;  // as the feeder saw them
int g_desireMode = 1;  // [debug] netclone_desire: 0 off, 1 move vector + heading + 0x33f bits, 2 the whole desire

void FeederHook(uintptr_t actor, uintptr_t inputs, uintptr_t ctx) {
    g_feederOrig(actor, inputs, ctx);
    if (g_cloneGoh && actor == ActorFromGohHandle(g_cloneGoh)) g_cloneInputs = inputs;
    if (g_cloneGoh && actor == ActorFromGohHandle(SandboxPlayerGoh())) g_playerInputs = inputs;
    if (g_cloneGoh && g_desireMode) {
        if (actor == ActorFromGohHandle(SandboxPlayerGoh())) {
            std::memcpy(g_playerDesire, reinterpret_cast<void*>(inputs + 0x240), sizeof(g_playerDesire));
            g_haveDesire = true;
        } else if (g_haveDesire && actor == ActorFromGohHandle(g_cloneGoh)) {
            if (g_desireMode == 2) {
                std::memcpy(reinterpret_cast<void*>(inputs + 0x240), g_playerDesire, sizeof(g_playerDesire));
            } else {
                std::memcpy(reinterpret_cast<void*>(inputs + 0x290), g_playerDesire + 0x50, 0x10);  // move vector
                std::memcpy(reinterpret_cast<void*>(inputs + 0x310), g_playerDesire + 0xd0, 4);     // heading
                *reinterpret_cast<uint8_t*>(inputs + 0x33f) |= g_playerDesire[0xff] & 0xc2;        // move bits
            }
        }
    }
    static ULONGLONG nextClone = 0, nextPlayer = 0;
    if (!g_cloneGoh) return;
    const bool clone = actor == ActorFromGohHandle(g_cloneGoh), player = actor == ActorFromGohHandle(SandboxPlayerGoh());
    ULONGLONG& next = clone ? nextClone : nextPlayer;
    if ((!clone && !player) || GetTickCount64() < next) return;
    next = GetTickCount64() + 1000;
    float dir = 0.0f, speed = 0.0f;
    std::memcpy(&dir, reinterpret_cast<void*>(inputs + 0x320), 4);
    std::memcpy(&speed, reinterpret_cast<void*>(inputs + 0x32c), 4);
    char desire[0x40 * 3 + 1] = {};
    for (int i = 0; i < 0x40; ++i) sprintf_s(desire + i * 3, 4, "%02x ", *reinterpret_cast<uint8_t*>(inputs + 0x240 + i));
    Log("netclone: %s after brain: inputs dir %.2f speed %.2f gait %u flags 33e %02x 33f %02x 340 %02x | desire(+0x240) %s", clone ? "clone " : "player", dir, speed,
        *reinterpret_cast<uint8_t*>(inputs + 0x33c), *reinterpret_cast<uint8_t*>(inputs + 0x33e),
        *reinterpret_cast<uint8_t*>(inputs + 0x33f), *reinterpret_cast<uint8_t*>(inputs + 0x340), desire);
}

// [debug] diagnosis: the locomotion request builder FUN_140ba6a80(?, desire = inputs +0x240, ?, out, ?), every actor.
using BuilderFn = void (*)(void*, uintptr_t desire, uint8_t, void*, uint32_t);
BuilderFn g_builderOrig = nullptr;
// mov rax,rsp; mov [rax+20h],r9; mov [rax+18h],r8b; mov [rax+8],rcx  (15 bytes, position independent)
constexpr uint8_t kBuilderPrologue[15] = {0x48, 0x8B, 0xC4, 0x4C, 0x89, 0x48, 0x20, 0x44, 0x88, 0x40, 0x18, 0x48, 0x89, 0x48, 0x08};
int g_builderCalls = 0;

void BuilderHook(void* a1, uintptr_t desire, uint8_t a3, void* out, uint32_t a5) {
    const uintptr_t clone = g_cloneGoh ? ActorFromGohHandle(g_cloneGoh) : 0;
    const bool isClone = g_cloneInputs && desire == g_cloneInputs + 0x240;
    if (g_playerInputs && desire == g_playerInputs + 0x240) {
        static ULONGLONG nextP = 0;
        if (GetTickCount64() > nextP) nextP = GetTickCount64() + 5000, Log("netclone: builder runs for the player (desire %p)", reinterpret_cast<void*>(desire));
    }
    float mx = 0.0f, mz = 0.0f;
    if (isClone) std::memcpy(&mx, reinterpret_cast<void*>(desire + 0x50), 4), std::memcpy(&mz, reinterpret_cast<void*>(desire + 0x58), 4);
    g_builderOrig(a1, desire, a3, out, a5);
    if (!isClone) return;
    ++g_builderCalls;
    static ULONGLONG next = 0;
    if (GetTickCount64() < next) return;
    next = GetTickCount64() + 1000;
    const uintptr_t motion = Ptr(clone + 0x38), cc = Ptr(clone + 0x88);
    float b0 = 0.0f, b4 = 0.0f;
    std::memcpy(&b0, reinterpret_cast<void*>(motion + 0xab0), 4), std::memcpy(&b4, reinterpret_cast<void*>(motion + 0xab4), 4);
    Log("netclone: builder for the clone (%d calls so far): in move %.2f / %.2f, 33e %02x 33f %02x, cc+0xb00 %u cc+0x938 %u "
        "on ground %u | out blend %.2f / %.2f, gait %u", g_builderCalls, mx, mz, *reinterpret_cast<uint8_t*>(desire + 0xfe),
        *reinterpret_cast<uint8_t*>(desire + 0xff), U32(cc + 0xb00), U32(cc + 0x938), Byte(cc + 0x716), b0, b4, U32(motion + 0xad4));
}

// [debug] diagnosis: the brain (behaviour holder) update FUN_140b0ba10(holder, ?, stage mask, ?, ?, ?); stage bit 13
// is the locomotion request (FUN_140b61910 -> FUN_140ba6a80), run only if actor+0x60 is null or alive with +0x160 past.
using HolderUpdateFn = uint64_t (*)(uintptr_t holder, uint32_t p2, uint32_t mask, uint32_t p4, uint64_t p5, uint64_t p6);
HolderUpdateFn g_holderOrig = nullptr;
// mov rax,rsp; push rbx; push rsi; push rdi; push r14; sub rsp,0B8h  (15 bytes, position independent)
constexpr uint8_t kHolderPrologue[15] = {0x48, 0x8B, 0xC4, 0x53, 0x56, 0x57, 0x41, 0x56, 0x48, 0x81, 0xEC, 0xB8, 0x00, 0x00, 0x00};

uint64_t HolderUpdateHook(uintptr_t holder, uint32_t p2, uint32_t mask, uint32_t p4, uint64_t p5, uint64_t p6) {
    struct Stat { int calls = 0, withLoco = 0; uint32_t orMask = 0; ULONGLONG next = 0; };
    static Stat clone, player;
    Stat* st = nullptr;
    const char* who = "";
    if (g_cloneGoh) {
        if (const uintptr_t a = ActorFromGohHandle(g_cloneGoh); a && holder == Ptr(a + 0x40)) st = &clone, who = "clone ";
        else if (const uintptr_t b = ActorFromGohHandle(SandboxPlayerGoh()); b && holder == Ptr(b + 0x40)) st = &player, who = "player";
    }
    if (st) {
        ++st->calls;
        st->orMask |= mask;
        if (mask & (1u << 13)) ++st->withLoco;
        if (GetTickCount64() > st->next) {
            st->next = GetTickCount64() + 1000;
            const uintptr_t actor = Ptr(holder + 0x10), health = Ptr(actor + 0x60);
            float hp = -1.0f, until = -1.0f;
            if (health && IsReadable(health + 0x160, 4))
                std::memcpy(&hp, reinterpret_cast<void*>(health + 0x20), 4), std::memcpy(&until, reinterpret_cast<void*>(health + 0x160), 4);
            Log("netclone: brain update %s: %d calls/s, %d with the locomotion stage, masks seen %08x, pending +0x3ec %08x | "
                "health %.0f, +0x160 %.2f, game time %.2f", who, st->calls, st->withLoco, st->orMask, U32(holder + 0x3ec), hp, until,
                *reinterpret_cast<float*>(GameAddr(0x142314D3C)));
            st->calls = st->withLoco = 0, st->orMask = 0;
        }
    }
    return g_holderOrig(holder, p2, mask, p4, p5, p6);
}

// [debug] diagnosis: the motion update FUN_140ce95f0(motion, ...): calls per second for the player's and the clone's.
using MotionFn = uint64_t (*)(uintptr_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);
MotionFn g_motionOrig = nullptr;
// push rbx; push rbp; push rsi; push rdi; push r13; sub rsp,110h  (14 bytes, position independent)
constexpr uint8_t kMotionPrologue[14] = {0x40, 0x53, 0x55, 0x56, 0x57, 0x41, 0x55, 0x48, 0x81, 0xEC, 0x10, 0x01, 0x00, 0x00};

uint64_t MotionHook(uintptr_t m, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7, uint64_t a8) {
    static int clone = 0, player = 0;
    static ULONGLONG next = 0;
    if (g_cloneGoh) {
        const uintptr_t c = ActorFromGohHandle(g_cloneGoh), p = ActorFromGohHandle(SandboxPlayerGoh());
        if (c && m == Ptr(c + 0x38)) ++clone;
        else if (p && m == Ptr(p + 0x38)) ++player;
        if (GetTickCount64() > next) {
            next = GetTickCount64() + 1000;
            Log("netclone: motion update calls/s: player %d, clone %d", player, clone);
            clone = player = 0;
        }
    }
    return g_motionOrig(m, a2, a3, a4, a5, a6, a7, a8);
}

// [debug] diagnosis: the locomotion component's per-frame update FUN_140cfbc90(loco) (vtable 0x141D47A58 +0x18), which
// runs the leg cycle FUN_140cf1c60: calls per second for the player's and the clone's, and who calls it.
using LocoFn = void (*)(uintptr_t);
LocoFn g_locoOrig = nullptr;
// push rbx; sub rsp,30h; cmp qword ptr [rcx+18h],0; mov rbx,rcx  (14 bytes, position independent)
constexpr uint8_t kLocoPrologue[14] = {0x40, 0x53, 0x48, 0x83, 0xEC, 0x30, 0x48, 0x83, 0x79, 0x18, 0x00, 0x48, 0x8B, 0xD9};

void LocoHook(uintptr_t loco) {
    static int clone = 0, player = 0;
    static ULONGLONG next = 0;
    static void* playerCaller = nullptr;
    if (g_cloneGoh) {
        auto locoOf = [](uintptr_t actor) -> uintptr_t {
            const uintptr_t m = actor ? Ptr(actor + 0x38) : 0, c = m ? Ptr(m + 0xaa8) : 0;
            return c ? Ptr(c + 0x58) : 0;
        };
        if (loco == locoOf(ActorFromGohHandle(g_cloneGoh))) ++clone;
        else if (loco == locoOf(ActorFromGohHandle(SandboxPlayerGoh()))) ++player, playerCaller = _ReturnAddress();
        if (GetTickCount64() > next) {
            next = GetTickCount64() + 1000;
            Log("netclone: leg-cycle update calls/s: player %d, clone %d (player's called from %p)", player, clone, playerCaller);
            clone = player = 0;
        }
    }
    g_locoOrig(loco);
}

void LogState(const char* who, uintptr_t netobj, uintptr_t actor) {
    const uintptr_t motion = Ptr(actor + 0x38), cc = Ptr(actor + 0x88);
    char loco[0x24 * 3 + 1] = {};
    for (int i = 0; i < 0x24; ++i) sprintf_s(loco + i * 3, 4, "%02x ", Byte(netobj + 0x3bc + i));
    Log("netclone: %s actor %p +0x118 %02x stance %08x gait(motion+0xad4) %u actions %u | loco %s", who,
        reinterpret_cast<void*>(actor), Byte(actor + 0x118), cc ? U32(cc + 0xb40) : 0, motion ? U32(motion + 0xad4) : 0,
        Byte(netobj + 0x451), loco);
    // the brain: behaviour holder actor+0x40, its active behaviour (+0x388), the inputs block (+0x3b8) the clone
    // feeder writes (speed +0x32c, gait +0x33c, flags +0x33e / +0x340), and the motion's gait override (+0xac4, +0xc6e)
    const uintptr_t holder = Ptr(actor + 0x40);
    const uintptr_t beh = holder ? Ptr(holder + 0x388) : 0;
    const uintptr_t in = holder ? holder + 0x3b8 : 0;
    float speed = 0.0f;
    if (in && IsReadable(in + 0x32c, 4)) std::memcpy(&speed, reinterpret_cast<void*>(in + 0x32c), 4);
    float blendA = 0.0f, blendB = 0.0f;
    if (motion && IsReadable(motion + 0xab0, 8)) {
        std::memcpy(&blendA, reinterpret_cast<void*>(motion + 0xab0), 4);
        std::memcpy(&blendB, reinterpret_cast<void*>(motion + 0xab4), 4);
    }
    const uintptr_t locoComp = motion && Ptr(motion + 0xaa8) ? Ptr(Ptr(motion + 0xaa8) + 0x58) : 0;
    float l48 = 0.0f, l54 = 0.0f, ld4 = 0.0f;
    if (locoComp && IsReadable(locoComp + 0x17d4, 4)) {
        std::memcpy(&l48, reinterpret_cast<void*>(locoComp + 0x1748), 4);
        std::memcpy(&l54, reinterpret_cast<void*>(locoComp + 0x1754), 4);
        std::memcpy(&ld4, reinterpret_cast<void*>(locoComp + 0x17d4), 4);
    }
    if (locoComp && IsReadable(locoComp + 0x2408, 8)) {
        const uintptr_t table = Ptr(locoComp + 0x20);
        uint64_t clips[5] = {};
        for (int g = 0; g < 5; ++g) clips[g] = table && IsReadable(table + g * 0x80, 8) ? Ptr(table + g * 0x80) : 0;
        float phase = 0.0f, rate = 0.0f;
        std::memcpy(&phase, reinterpret_cast<void*>(locoComp + 0x1718), 4);
        std::memcpy(&rate, reinterpret_cast<void*>(locoComp + 0x1714), 4);
        Log("netclone: %s leg cycle: clip +0x15e8 %p out +0x1568 %p | gait +0x16f4 %u phase +0x1718 %.2f rate %.2f | clip table %p: "
            "%llx %llx %llx %llx %llx | loco +0x18 %p +0x2409 %02x vt %p | actor +0xb8 %p +0xd8 %p +0x112 %02x +0x144 %08x cc+0xb95 %02x", who,
            reinterpret_cast<void*>(Ptr(locoComp + 0x15e8)), reinterpret_cast<void*>(Ptr(locoComp + 0x1568)), U32(locoComp + 0x16f4),
            phase, rate, reinterpret_cast<void*>(table), clips[0], clips[1], clips[2], clips[3], clips[4],
            reinterpret_cast<void*>(Ptr(locoComp + 0x18)), Byte(locoComp + 0x2409), reinterpret_cast<void*>(Ptr(locoComp)),
            reinterpret_cast<void*>(Ptr(actor + 0xb8)), reinterpret_cast<void*>(Ptr(actor + 0xd8)), Byte(actor + 0x112),
            U32(actor + 0x144), cc ? Byte(cc + 0xb95) : 0xff);
    }
    if (motion && IsReadable(motion + 0xc3c, 4))
        Log("netclone: %s motion anim: +0xa18 %p +0xa20 %p +0xa28 %p +0xb18 %p +0x9a8 %p +0xc3c %d | actor +0x50 %p", who,
            reinterpret_cast<void*>(Ptr(motion + 0xa18)), reinterpret_cast<void*>(Ptr(motion + 0xa20)),
            reinterpret_cast<void*>(Ptr(motion + 0xa28)), reinterpret_cast<void*>(Ptr(motion + 0xb18)),
            reinterpret_cast<void*>(Ptr(motion + 0x9a8)), static_cast<int>(U32(motion + 0xc3c)), reinterpret_cast<void*>(Ptr(actor + 0x50)));
    Log("netclone: %s move blend (motion +0xab0 / +0xab4) %.2f / %.2f, effective gait %u | loco comp +0x1748 %.2f +0x1754 %.2f +0x17d4 %.2f",
        who, blendA, blendB, motion ? U32(motion + 0xad4) : 0, l48, l54, ld4);
    Log("netclone: %s brain holder %p behaviour %p vt %p | inputs speed %.2f gait %u flags %02x %02x | motion +0xac4 %u +0xc6e %u +0xc6d %u", who,
        reinterpret_cast<void*>(holder), reinterpret_cast<void*>(beh), reinterpret_cast<void*>(beh ? Ptr(beh) : 0), speed,
        in ? Byte(in + 0x33c) : 0xff, in ? Byte(in + 0x33e) : 0xff, in ? Byte(in + 0x340) : 0xff, motion ? U32(motion + 0xac4) : 0,
        motion ? Byte(motion + 0xc6e) : 0xff, motion ? Byte(motion + 0xc6d) : 0xff);
}

}  // namespace

void LoadNetCloneConfig(const wchar_t* ini) {
    g_enabled = GetPrivateProfileIntW(L"debug", L"netclone", 0, ini) != 0;
    g_desireMode = static_cast<int>(GetPrivateProfileIntW(L"debug", L"netclone_desire", 1, ini));
    if (g_enabled && !g_feederOrig) {
        g_feederOrig = reinterpret_cast<FeederFn>(DetourPic(GameAddr(0x1404971D0), kFeederPrologue, sizeof(kFeederPrologue),
                                                            reinterpret_cast<void*>(&FeederHook)));
        Log("netclone: feeder hook %s", g_feederOrig ? "installed" : "FAILED");
        g_builderOrig = reinterpret_cast<BuilderFn>(DetourPic(GameAddr(0x140BA6A80), kBuilderPrologue, sizeof(kBuilderPrologue),
                                                              reinterpret_cast<void*>(&BuilderHook)));
        Log("netclone: builder hook %s", g_builderOrig ? "installed" : "FAILED");
        g_holderOrig = reinterpret_cast<HolderUpdateFn>(DetourPic(GameAddr(0x140B0BA10), kHolderPrologue, sizeof(kHolderPrologue),
                                                                  reinterpret_cast<void*>(&HolderUpdateHook)));
        Log("netclone: brain-update hook %s", g_holderOrig ? "installed" : "FAILED");
        g_motionOrig = reinterpret_cast<MotionFn>(DetourPic(GameAddr(0x140CE95F0), kMotionPrologue, sizeof(kMotionPrologue),
                                                            reinterpret_cast<void*>(&MotionHook)));
        Log("netclone: motion-update hook %s", g_motionOrig ? "installed" : "FAILED");
        g_locoOrig = reinterpret_cast<LocoFn>(DetourPic(GameAddr(0x140CFBC90), kLocoPrologue, sizeof(kLocoPrologue),
                                                        reinterpret_cast<void*>(&LocoHook)));
        Log("netclone: leg-cycle hook %s", g_locoOrig ? "installed" : "FAILED");
    }
    g_apply = GetPrivateProfileIntW(L"debug", L"netclone_apply", 0, ini) != 0;
    wchar_t b[32];
    GetPrivateProfileStringW(L"debug", L"netclone_side_m", L"3", b, 32, ini);
    g_side = static_cast<float>(_wtof(b));
    g_brainEvent = static_cast<int>(GetPrivateProfileIntW(L"debug", L"netclone_brain_event", 0, ini));
    g_playerComponents = GetPrivateProfileIntW(L"debug", L"netclone_player_components", 1, ini) != 0;
    g_clear40 = GetPrivateProfileIntW(L"debug", L"netclone_clear_40", 1, ini) != 0;
    g_copyC3c = GetPrivateProfileIntW(L"debug", L"netclone_c3c", 1, ini) != 0;
    g_bit112 = GetPrivateProfileIntW(L"debug", L"netclone_112", 1, ini) != 0;
    g_set7e4 = GetPrivateProfileIntW(L"debug", L"netclone_7e4", 1, ini) != 0;
    g_local = GetPrivateProfileIntW(L"debug", L"netclone_local", 0, ini) != 0;
    g_sendPos = GetPrivateProfileIntW(L"debug", L"netclone_pos", 1, ini) != 0;
    g_ownership = GetPrivateProfileIntW(L"debug", L"netclone_ownership", 1, ini) != 0;
    g_quatSign = static_cast<int>(GetPrivateProfileIntW(L"debug", L"netclone_quat_sign", 1, ini)) < 0 ? -1.0f : 1.0f;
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
    // the clone walks the player's path, shifted g_side metres along world x
    const Vec3 at{pos.x + g_side, pos.y, pos.z};
    if (!g_cloneGoh) {
        Log("netclone: spawning the clone actor (FUN_140221c20, flags player | clone)");
        g_cloneGoh = SpawnClone(at, heading);
        Log("netclone: clone goh 0x%08x, actor %p", g_cloneGoh, reinterpret_cast<void*>(ActorFromGohHandle(g_cloneGoh)));
        if (!g_cloneGoh) { g_failed = true; return; }
        // like our puppets, the clone always gets the full actor update (the reduced one skips its locomotion)
        SetFullUpdateActor(ActorFromGohHandle(g_cloneGoh));
        // template_player actors are made without an AI component (actor+0x28), and the locomotion runs in its update:
        // the same step our NPC puppets needed (sandbox.cpp PreparePuppetLocomotion, FUN_140af93c0 creates it)
        {
            const uintptr_t a = ActorFromGohHandle(g_cloneGoh);
            const uintptr_t before = a ? Ptr(a + 0x28) : 0;
            PreparePuppetLocomotion(g_cloneGoh);
            Log("netclone: clone AI component %p -> %p", reinterpret_cast<void*>(before), reinterpret_cast<void*>(a ? Ptr(a + 0x28) : 0));
            // a clone (spawn flag 8, noPlayerInfo) is built without the player components our puppets get; with
            // them puppets animate ([debug] netclone_player_components)
            if (a) ApplyStoryComponentMask(a, "netclone");  // hands and the rest of the story outfit
            if (a && g_playerComponents) {
                const bool ok = GivePlayerComponents(a);
                Log("netclone: clone player components %s: +0xb8 %p +0xd8 %p", ok ? "added" : "FAILED",
                    reinterpret_cast<void*>(Ptr(a + 0xb8)), reinterpret_cast<void*>(Ptr(a + 0xd8)));
            }
        }
        g_clone = MakeNetObject(g_cloneGoh, 0x52444D5000000002ull, true);
        Log("netclone: clone NetGOHActor %p (vt %p)", reinterpret_cast<void*>(g_clone), reinterpret_cast<void*>(Ptr(g_clone)));
        g_owner = MakeNetObject(SandboxPlayerGoh(), 0x52444D5000000001ull, false);
        if (g_owner) *reinterpret_cast<uint8_t*>(g_owner + 0x5a) |= 1;  // IsLocal: the player owns its object
        // What the net object manager does right after creating a clone: tell the object its ownership (vfunc +0x38,
        // FUN_14048ede0(obj, changed, ?)): for a remote object it resets the actor's AI component (FUN_140b29c00 on
        // actor+0x28 +0xc60), copies IsLocal to actor +0x118 bit1 and more ([debug] netclone_ownership).
        if (g_clone && g_ownership) {
            using Own = void (*)(uintptr_t, uint8_t, uint8_t);
            reinterpret_cast<Own>(Ptr(Ptr(g_clone) + 0x38))(g_clone, 1, 0);
            Log("netclone: clone ownership set (remote)");
        }
        // The brain start event the build step (FUN_140264bb4) sends a player actor: {u64 0x18, u8 clone, u32 0x2f, u32*
        // goh id}, to the AI component actor+0x28 (FUN_140bee870) and the brain actor+0x40 (FUN_140b0e510). A clone gets
        // none there; here it gets the player one with its clone flag set ([debug] netclone_brain_event, 0 = none).
        if (g_brainEvent) {
            const uintptr_t actor = ActorFromGohHandle(g_cloneGoh);
            const uintptr_t goh = GohObject(g_cloneGoh);
            uint32_t id = goh ? *reinterpret_cast<uint32_t*>(goh + 0x18) : 0;
            struct alignas(8) Event { uint64_t kind; uint8_t clone; uint8_t pad[3]; uint32_t type; uint32_t* id; } ev{0x18, 1, {}, static_cast<uint32_t>(g_brainEvent), &id};
            using Send = void (*)(uintptr_t, void*);
            if (const uintptr_t ai = Ptr(actor + 0x28)) reinterpret_cast<Send>(GameAddr(0x140BEE870))(ai, &ev);
            if (const uintptr_t brain = Ptr(actor + 0x40)) reinterpret_cast<Send>(GameAddr(0x140B0E510))(brain, &ev);
            Log("netclone: brain event 0x%x sent to the clone", g_brainEvent);
        }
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
    // The clone's health: the game's clone code applies the synced health, which this spike does not carry yet; at 0
    // the clone counts as dead and its brain skips the locomotion stage. Kept at the player's for now.
    // the locomotion feeder (FUN_140493e80) puts the owner's locomotion blend values (block +0x3bc words 0 / 1) into the
    // clone's locomotion component (+0x1748 / +0x1754) only while the clone object's +0x7e4 is set ([debug] netclone_7e4)
    if (g_set7e4) *reinterpret_cast<uint8_t*>(g_clone + 0x7e4) = 1;
    if (g_bit112) *reinterpret_cast<uint8_t*>(cloneActor + 0x112) |= 1;
    // motion +0xc3c: 0 on the player, -1 on the clone; the motion update picks its animation-set path by it
    // (>= 0: the table at 0x141C559D0). The clone gets the player's ([debug] netclone_c3c)
    if (g_copyC3c) {
        const uintptr_t pm = Ptr(playerActor + 0x38), cm = Ptr(cloneActor + 0x38);
        if (pm && cm) *reinterpret_cast<int32_t*>(cm + 0xc3c) = *reinterpret_cast<int32_t*>(pm + 0xc3c);
    }  // the player has it, the clone not ([debug] netclone_112)
    if (g_local) *reinterpret_cast<uint8_t*>(cloneActor + 0x118) |= 2;  // every frame: the apply copies IsLocal back
    const uintptr_t cloneHealth = Ptr(cloneActor + 0x60), playerHealth = Ptr(playerActor + 0x60);
    if (g_apply) reinterpret_cast<Fn>(Ptr(Ptr(g_clone) + 0x20))(g_clone, noManager);  // the clone's per-frame apply
    if (cloneHealth && playerHealth && IsReadable(cloneHealth + 0x20, 4)) {
        float& hp = *reinterpret_cast<float*>(cloneHealth + 0x20);
        const float want = *reinterpret_cast<float*>(playerHealth + 0x20);
        static bool logged = false;
        if (hp != want && !logged) logged = true, Log("netclone: clone health %.0f after the apply, set to %.0f", hp, want);
        hp = want;
        // the motion update runs the leg cycle (FUN_140ceaa40 -> loco FUN_140cfbc90) only while health +0x150 bit 0x40
        // is clear: the zeroed health marked the clone that way on its first frame, and a restored number does not
        // clear it ([debug] netclone_clear_40)
        uint32_t& hf = *reinterpret_cast<uint32_t*>(cloneHealth + 0x150);
        static ULONGLONG nextFlags = 0;
        if (GetTickCount64() > nextFlags) {
            nextFlags = GetTickCount64() + 2000;
            Log("netclone: health +0x150 flags: player %08x, clone %08x", *reinterpret_cast<uint32_t*>(playerHealth + 0x150), hf);
        }
        if (g_clear40) hf &= ~0x40u;
    }
    // Position: about 10 "received" transforms a second, as a network would deliver them; the game blends in between.
    static ULONGLONG nextSend = 0;
    static Vec3 lastAt{};
    static ULONGLONG lastAtMs = 0;
    if (g_sendPos && now >= nextSend) {
        nextSend = now + 100;
        const float dt = lastAtMs ? (now - lastAtMs) / 1000.0f : 0.0f;
        alignas(16) const float p[4] = {at.x, at.y, at.z, 0.0f};
        alignas(16) const float v[4] = {dt > 0 ? (at.x - lastAt.x) / dt : 0.0f, dt > 0 ? (at.y - lastAt.y) / dt : 0.0f,
                                        dt > 0 ? (at.z - lastAt.z) / dt : 0.0f, 0.0f};
        // rotation about y by the heading (the game's matrices: row 0 = (cos h, 0, -sin h))
        alignas(16) const float q[4] = {0.0f, std::sin(h * 0.5f) * g_quatSign, 0.0f, std::cos(h * 0.5f)};
        alignas(16) const float w[4] = {};
        ReceiveTransform(g_clone, p, q, v, w);
        lastAt = at, lastAtMs = now;
    }
    static ULONGLONG nextLog = 0;
    if (now > nextLog) {
        nextLog = now + 1000;
        LogState("player", g_owner, playerActor);
        LogState("clone ", g_clone, cloneActor);
        Vec3 cp{};
        float ch = 0.0f;
        if (GetPuppetPose(g_cloneGoh, cp, ch))
            Log("netclone: target (%.2f, %.2f, %.2f) h %.0f | clone (%.2f, %.2f, %.2f) h %.0f | gap %.2f m", at.x, at.y, at.z,
                heading, cp.x, cp.y, cp.z, ch, std::sqrt((cp.x - at.x) * (cp.x - at.x) + (cp.z - at.z) * (cp.z - at.z)));
    }
}

}  // namespace rdmp
