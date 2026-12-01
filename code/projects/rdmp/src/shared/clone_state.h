#pragma once
// A player's state for the game's own clone code (game/netclone.cpp, the netclone spike in network mode): the synced
// blocks of their NetGOHActor as their game gathered them, plus what the clone feeder does not write (move vector,
// heading, move bits) and their transform. The bytes are packed and read by the game DLL only; the client and server
// pass them on. The server stamps who sent it and relays it to everyone else, unreliable sequenced (a newer state
// replaces a lost one).
#include <networking/rpc/rpc.h>

#include <cstdint>

namespace RDMP::Shared {

struct CloneState {
    static constexpr auto kIdentifier = FW_RPC_IDENTIFIER("RDMP::CloneState");
    static constexpr uint16_t kMaxSize = 640;

    uint64_t sender = 0;  // server -> clients: the sender's network id (the server sets it)
    uint16_t size   = 0;
    uint8_t data[kMaxSize] = {};

    void Serialize(MafiaNet::BitStream* bs, bool write) {
        bs->Serialize(write, sender);
        bs->Serialize(write, size);
        if (size > kMaxSize) size = 0;  // a malformed one carries nothing
        bs->Serialize(write, reinterpret_cast<char*>(data), size);
    }
};

}  // namespace RDMP::Shared
