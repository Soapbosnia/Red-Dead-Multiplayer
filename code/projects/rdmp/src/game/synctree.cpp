// [debug] synctree_dump=1: reverse-engineering aid. Once the world is up, walks the console game's NetGOHActor sync
// tree (built by FUN_14049a080 into DAT_142b586f0) and logs every node: kind, vtable, the byte offset of its field in
// the NetGOHActor (+0x20), the other header words and, for a leaf, its accessor's vtable. Parents are a wrapper
// (vt 0x141D69B28: one child at +0x28) or a composite (vt 0x141D699D8: child array at +0x28, count at +0x30). A child's
// +0x18 points back to its parent. re/NOTES.md "The NetGOHActor sync map".
#include "synctree.h"

#include <windows.h>

#include <cstdint>
#include <set>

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
    Log("synctree: %sleaf vt %llx field +0x%03x | 22 %04x 24 %04x 26 %02x | accessor vt %llx | 30 %04x 32 %04x 34 %04x 36 %02x",
        indent, static_cast<unsigned long long>(vt), U16(node + 0x20), U16(node + 0x22), U16(node + 0x24), U8(node + 0x26),
        static_cast<unsigned long long>(Rel(Ptr(acc))), U16(node + 0x30), U16(node + 0x32), U16(node + 0x34), U8(node + 0x36));
}

}  // namespace

void LoadSyncTreeConfig(const wchar_t* ini) { g_dump = GetPrivateProfileIntW(L"debug", L"synctree_dump", 0, ini) != 0; }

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

}  // namespace rdmp
