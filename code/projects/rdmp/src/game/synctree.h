#pragma once
// Reverse-engineering aid: dumps the console game's NetGOHActor sync tree ([debug] synctree_dump=1, synctree.cpp).

namespace rdmp {

void LoadSyncTreeConfig(const wchar_t* ini);
// Once per frame on the main thread; dumps once, after the world is up.
void SyncTreeFrame();
// [debug] syncwatch=1 (with netclone=3): which sync fields change per scripted action.
void SyncWatchFrame();

}  // namespace rdmp
