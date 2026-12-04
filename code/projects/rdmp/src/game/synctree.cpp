// [debug] synctree_dump=1: reverse-engineering aid. Once the world is up, walks the console game's NetGOHActor sync
// tree (built by FUN_14049a080 into DAT_142b586f0) and logs every node: kind, vtable, the byte offset of its field in
// the NetGOHActor (+0x20), the other header words and, for a leaf, its accessor's vtable. Parents are a wrapper
// (vt 0x141D69B28: one child at +0x28) or a composite (vt 0x141D699D8: child array at +0x28, count at +0x30). A child's
// +0x18 points back to its parent. re/NOTES.md "The NetGOHActor sync map".
#include "synctree.h"

#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <set>
#include <string>
#include <vector>

#include "netclone.h"
#include "puppet_player.h"

#include "log.h"
#include "memcheck.h"
#include "patch.h"
#include "sandbox.h"

namespace rdmp {
namespace {

constexpr uintptr_t kTreeRoot = 0x142B586F0;  // *(this) = the NetGOHActor sync tree's root node
constexpr uintptr_t kWrapperVt = 0x141D69B28;
constexpr uintptr_t kCompositeVt = 0x141D699D8;

bool g_dump = false;
bool g_watch = false;  // [debug] syncwatch=1 (needs netclone=3: the owner object)

// A leaf of the tree as the watcher uses it: field offset, byte size, encoding.
struct Leaf {
    uint16_t off;
    uint8_t size;
    uint8_t isFloat;
    const char* type;
};
std::vector<Leaf> g_leaves;

void LeafInfo(uintptr_t vt, uint16_t bits, uint8_t& size, uint8_t& isFloat, const char*& type) {
    isFloat = 0;
    switch (vt) {
    case 0x141D69AA0: size = 1, type = "bool"; return;
    case 0x141D69BB8: size = 1, type = "u8"; return;
    case 0x141D69C40: size = 1, type = "s8"; return;
    case 0x141D69CC8: size = 2, type = "u16"; return;
    case 0x141D69D50: size = 2, type = "s16"; return;
    case 0x141D69DD8: size = 4, type = "u32"; return;
    case 0x141D69E60: size = 4, type = "s32"; return;
    case 0x141D6A498: size = 4, isFloat = 1, type = "float"; return;
    case 0x141D6A520: size = 4, isFloat = 1, type = "rfloat"; return;
    case 0x141D6A5A8: size = 4, isFloat = 1, type = "angle"; return;
    case 0x141D6A6D0: size = 4, isFloat = 1, type = "f16"; return;
    case 0x141D6A758: size = 12, isFloat = 1, type = "vec3"; return;
    case 0x141D6A968: size = 16, isFloat = 1, type = "xform"; return;  // (only the first row is compared)
    case 0x141CBB0F8: size = 8, type = "u48"; return;
    default: break;
    }
    size = bits <= 8 ? 1 : bits <= 16 ? 2 : 4;  // n-bit ints: the smallest whole type
    type = "uint";
}
int g_nodes = 0;
std::set<uintptr_t> g_seen;

uintptr_t Ptr(uintptr_t a) { return IsReadable(a, 8) ? *reinterpret_cast<uintptr_t*>(a) : 0; }
uint16_t U16(uintptr_t a) { return IsReadable(a, 2) ? *reinterpret_cast<uint16_t*>(a) : 0xffff; }
uint8_t U8(uintptr_t a) { return IsReadable(a, 1) ? *reinterpret_cast<uint8_t*>(a) : 0xff; }

uintptr_t Rel(uintptr_t vt) { return vt ? vt - GameAddr(0x140000000) + 0x140000000 : 0; }  // as Ghidra addresses

void Walk(uintptr_t node, int depth) {
    if (!node || depth > 24 || ++g_nodes > 2000 || !IsReadable(node, 0x38) || !g_seen.insert(node).second) return;
    const uintptr_t vt = Rel(Ptr(node));
    char indent[64] = {};
    for (int i = 0; i < depth && i < 30; ++i) indent[i * 2] = ' ', indent[i * 2 + 1] = ' ';
    if (vt == kWrapperVt) {
        Log("synctree: %swrapper %p", indent, reinterpret_cast<void*>(node));
        Walk(Ptr(node + 0x28), depth + 1);
        return;
    }
    if (vt == kCompositeVt) {
        const uintptr_t arr = Ptr(node + 0x28);
        const uint32_t count = U16(node + 0x30);  // +0x30 u16 count, +0x32 u16 capacity
        Log("synctree: %scomposite %p, %u children", indent, reinterpret_cast<void*>(node), count);
        for (uint32_t i = 0; i < count && i < 256 && arr; ++i) Walk(Ptr(arr + i * 8), depth + 1);
        return;
    }
    // a leaf: +0x20 field offset in the NetGOHActor, +0x22 / +0x24 / +0x26 header, +0x28 accessor, +0x30.. sizes
    const uintptr_t acc = Ptr(node + 0x28);
    {
        const uint16_t w30 = U16(node + 0x30), w32 = U16(node + 0x32);
        const uint16_t bits = (w30 && w30 <= 32) ? w30 : w32;
        Leaf l{U16(node + 0x20), 4, 0, "?"};
        LeafInfo(vt, bits, l.size, l.isFloat, l.type);
        if (l.off < 0x7f0) g_leaves.push_back(l);
    }
    Log("synctree: %sleaf vt %llx field +0x%03x | 22 %04x 24 %04x 26 %02x | accessor vt %llx | 30 %04x 32 %04x 34 %04x 36 %02x",
        indent, static_cast<unsigned long long>(vt), U16(node + 0x20), U16(node + 0x22), U16(node + 0x24), U8(node + 0x26),
        static_cast<unsigned long long>(Rel(Ptr(acc))), U16(node + 0x30), U16(node + 0x32), U16(node + 0x34), U8(node + 0x36));
}

}  // namespace

void LoadSyncTreeConfig(const wchar_t* ini) {
    g_dump = GetPrivateProfileIntW(L"debug", L"synctree_dump", 0, ini) != 0;
    g_watch = GetPrivateProfileIntW(L"debug", L"syncwatch", 0, ini) != 0;
    if (g_watch) g_dump = true;  // the watcher needs the leaf list
}

void SyncTreeFrame() {
    if (!g_dump || !IsWorldReady()) return;
    g_dump = false;
    // the tree is built when a session starts; without one, build it here (FUN_14049a080 takes no arguments)
    if (!Ptr(GameAddr(kTreeRoot))) {
        Log("synctree: no tree yet, building it (FUN_14049a080)");
        reinterpret_cast<void (*)()>(GameAddr(0x14049A080))();
    }
    const uintptr_t root = Ptr(GameAddr(kTreeRoot));
    Log("synctree: NetGOHActor sync tree root %p (vt %llx)", reinterpret_cast<void*>(root),
        static_cast<unsigned long long>(Rel(Ptr(root))));
    g_nodes = 0;
    g_seen.clear();
    Walk(root, 0);
    Log("synctree: %d nodes", g_nodes);
}

// [debug] syncwatch=1 (with netclone=3): runs a fixed action sequence on the local player (its input records) and logs,
// per phase, which sync fields of its owner NetGOHActor changed (gathered every frame by netclone.cpp), with their
// first and last values. Fields that also change while idle are listed once as noise.
namespace {
struct Phase {
    const char* name;
    int ms;
};
constexpr Phase kPhases[] = {
    {"idle", 4000},         {"walk", 4000},        {"sprint", 4000},   {"stop", 3000},       {"jump", 3000},
    {"turn standing", 3000}, {"aim", 4000},        {"aim + fire", 4000}, {"reload", 4000},   {"idle 2", 4000},
    {"cover tap", 3000},    {"cover leave", 3000}, {"end", 1000},
};
void PhaseControls(int phase, int t, PlayerControls& c) {
    std::memset(c.value, 0, sizeof(c.value));
    c.value[0x11] = c.value[0x12] = 0x7f;  // stick centred
    c.heading = 0.0f;
    c.valid = true;
    const char* n = kPhases[phase].name;
    if (!std::strcmp(n, "walk")) c.value[0x12] = 0x00;
    if (!std::strcmp(n, "sprint")) c.value[0x12] = 0x00, c.value[0x18] = (t % 400) < 200 ? 0xff : 0;
    if (!std::strcmp(n, "jump") && t < 300) c.value[0x18] = 0xff;
    if (!std::strcmp(n, "turn standing")) c.heading = static_cast<float>(t) / 3000.0f * 3.14159f;
    if (!std::strcmp(n, "aim") || !std::strcmp(n, "aim + fire")) c.value[0x19] = 0xff;
    if (!std::strcmp(n, "aim + fire") && (t % 700) < 120) c.value[0x09] = c.value[0x0d] = 0xff;
    if (!std::strcmp(n, "reload") && t < 200) c.value[0x0a] = c.value[0x0e] = c.value[0x17] = 0xff;
    if ((!std::strcmp(n, "cover tap") || !std::strcmp(n, "cover leave")) && t < 200) c.value[0x05] = 0xff;
}
std::string Value(uintptr_t a, const Leaf& l) {
    char b[64];
    if (l.isFloat) {
        float f[3] = {};
        std::memcpy(f, reinterpret_cast<void*>(a), l.size >= 12 ? 12 : 4);
        if (l.size >= 12) sprintf_s(b, "(%.2f %.2f %.2f)", f[0], f[1], f[2]);
        else sprintf_s(b, "%.3f", f[0]);
    } else {
        uint64_t v = 0;
        std::memcpy(&v, reinterpret_cast<void*>(a), l.size > 8 ? 8 : l.size);
        sprintf_s(b, "0x%llx", static_cast<unsigned long long>(v));
    }
    return b;
}
}  // namespace

void SyncWatchFrame() {
    static int phase = -1;
    static ULONGLONG phaseStart = 0;
    static std::vector<uint8_t> prev, first;
    static std::vector<int> changes;
    static std::vector<bool> noise;
    static PlayerControls c;
    if (!g_watch || g_leaves.empty()) return;
    const uintptr_t owner = NetCloneOwner();
    if (!owner) return;
    const ULONGLONG now = GetTickCount64();
    auto snapshot = [&](std::vector<uint8_t>& out) { out.assign(reinterpret_cast<uint8_t*>(owner), reinterpret_cast<uint8_t*>(owner) + 0x7f0); };
    auto report = [&](int p) {
        std::string line;
        int n = 0;
        for (size_t i = 0; i < g_leaves.size(); ++i) {
            if (!changes[i] || (p > 0 && noise[i])) continue;
            const Leaf& l = g_leaves[i];
            char b[160];
            sprintf_s(b, "+0x%03x %s x%d %s->%s; ", l.off, l.type, changes[i], Value(reinterpret_cast<uintptr_t>(first.data() + l.off), l).c_str(),
                      Value(owner + l.off, l).c_str());
            line += b;
            if (++n % 6 == 0) Log("syncwatch: [%s] %s", kPhases[p].name, line.c_str()), line.clear();
        }
        Log("syncwatch: [%s] %s(%d fields changed%s)", kPhases[p].name, line.c_str(), n, p > 0 ? ", idle noise left out" : " = noise");
        if (p == 0) for (size_t i = 0; i < g_leaves.size(); ++i) noise[i] = changes[i] != 0;
    };
    if (phase < 0) {  // start
        phase = 0, phaseStart = now;
        snapshot(prev), first = prev;
        changes.assign(g_leaves.size(), 0), noise.assign(g_leaves.size(), false);
        Log("syncwatch: %zu fields, %zu phases", g_leaves.size(), sizeof(kPhases) / sizeof(kPhases[0]));
    }
    if (phase >= static_cast<int>(sizeof(kPhases) / sizeof(kPhases[0]))) return;
    const int t = static_cast<int>(now - phaseStart);
    if (t >= kPhases[phase].ms) {
        report(phase);
        if (++phase >= static_cast<int>(sizeof(kPhases) / sizeof(kPhases[0]))) {
            SetLocalControlsOverride(nullptr);
            Log("syncwatch: done");
            return;
        }
        phaseStart = now;
        snapshot(first);
        changes.assign(g_leaves.size(), 0);
    }
    PhaseControls(phase, static_cast<int>(now - phaseStart), c);
    SetLocalControlsOverride(&c);
    const uint8_t* cur = reinterpret_cast<const uint8_t*>(owner);
    for (size_t i = 0; i < g_leaves.size(); ++i) {
        const Leaf& l = g_leaves[i];
        if (std::memcmp(cur + l.off, prev.data() + l.off, l.size)) ++changes[i];
    }
    snapshot(prev);
}

}  // namespace rdmp
