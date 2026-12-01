#pragma once
// Spike: the console game's leftover NetGOHActor sync driving a clone actor, in one game (netclone.cpp).

namespace rdmp {

void LoadNetCloneConfig(const wchar_t* ini);
// [debug] netclone: 0 off, 1 one-game clone, 2 network (remote players are clones; no puppets).
int NetCloneMode();
// Once per frame on the main thread (after the world is up).
void NetCloneFrame();

}  // namespace rdmp
