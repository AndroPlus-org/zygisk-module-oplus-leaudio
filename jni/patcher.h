#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace lea {

// A loaded ELF image: base + vaddr gives the in-memory address of vaddr.
struct Segment {
    uint64_t vaddr;
    uint64_t size;
    bool exec;
};

struct Image {
    const uint8_t* base = nullptr;
    std::vector<Segment> segments;
};

enum class State {
    Found,           // patch located; `expect` holds the current words
    AlreadyPatched,  // the target already contains the replacement (or an older variant)
    NotFound,        // signature did not match: leave the library untouched
};

struct Patch {
    std::string name;
    State state = State::NotFound;
    uint64_t vaddr = 0;
    std::vector<uint32_t> expect;
    std::vector<uint32_t> replace;
    std::string detail;
    bool code = true;  // false: patch lives in read-only data, restore PROT_READ afterwards
};

// Patch 1: keep LE Audio UUIDs in advertising data of non-OPPO devices.
Patch FindAdvStripPatch(const Image& img);
// Patch 2: keep LE Audio UUIDs in GATT service discovery results.
Patch FindGattFilterPatch(const Image& img);
// Patch 3: drop a VCP operation that timed out instead of waiting forever.
Patch FindVcpTimeoutPatch(const Image& img);
// Patch 4: ignore persist.bluetooth.gamemode, which forces a bidirectional GAME stream.
Patch FindGameModePatch(const Image& img);

std::vector<Patch> FindAllPatches(const Image& img);

}  // namespace lea
