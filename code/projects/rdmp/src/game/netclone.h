#pragma once
// Spike: the console game's leftover NetGOHActor sync driving a clone actor, in one game (netclone.cpp).

namespace rdmp {

void LoadNetCloneConfig(const wchar_t* ini);
// Once per frame on the main thread (after the world is up).
void NetCloneFrame();

}  // namespace rdmp
