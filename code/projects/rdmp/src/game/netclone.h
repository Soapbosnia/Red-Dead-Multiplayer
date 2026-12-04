#pragma once
#include <cstdint>
// Spike: the console game's leftover NetGOHActor sync driving a clone actor, in one game (netclone.cpp).

namespace rdmp {

void LoadNetCloneConfig(const wchar_t* ini);
// [debug] netclone: 0 off, 1 one-game clone, 2 network (remote players are clones; no puppets).
int NetCloneMode();
// The local player's owner NetGOHActor (0 until created), gathered every frame (modes 1-3; 3 = only this).
uintptr_t NetCloneOwner();
// Once per frame on the main thread (after the world is up).
void NetCloneFrame();

}  // namespace rdmp
