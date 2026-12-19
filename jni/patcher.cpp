#include "patcher.h"

#include <cstdio>
#include <cstring>

namespace lea {
namespace {

constexpr uint32_t kBtiC = 0xd503245f;
constexpr uint32_t kPaciasp = 0xd503233f;
constexpr uint32_t kCmpW2Imm2 = 0x7100085f;     // cmp w2, #0x2
constexpr uint32_t kMovW0Imm1 = 0x52800020;     // mov w0, #0x1
constexpr uint32_t kMovW1Imm3000 = 0x52817701;  // mov w1, #0xbb8

std::string Hex(uint64_t v) {
    char buf[32];
    snprintf(buf, sizeof(buf), "0x%llx", static_cast<unsigned long long>(v));
    return buf;
}

const Segment* SegmentOf(const Image& img, uint64_t vaddr, uint64_t len) {
    for (const auto& s : img.segments) {
        if (vaddr >= s.vaddr && vaddr + len <= s.vaddr + s.size) return &s;
    }
    return nullptr;
}

bool IsCode(const Image& img, uint64_t vaddr) {
    const Segment* s = SegmentOf(img, vaddr, 4);
    return s != nullptr && s->exec && (vaddr & 3) == 0;
}

uint32_t At(const Image& img, uint64_t vaddr) {
    uint32_t v;
    memcpy(&v, img.base + vaddr, sizeof(v));
    return v;
}

int64_t SignExtend(uint64_t value, int bits) {
    const uint64_t m = 1ULL << (bits - 1);
    return static_cast<int64_t>((value ^ m) - m);
}

// --- decoders --------------------------------------------------------------------------------

bool IsAdrp(uint32_t insn) { return (insn & 0x9f000000) == 0x90000000; }
uint32_t Rd(uint32_t insn) { return insn & 0x1f; }
uint32_t Rn(uint32_t insn) { return (insn >> 5) & 0x1f; }

uint64_t AdrpPage(uint64_t pc, uint32_t insn) {
    const uint64_t imm = (((insn >> 5) & 0x7ffff) << 2) | ((insn >> 29) & 3);
    return (pc & ~0xfffULL) + (SignExtend(imm, 21) << 12);
}

// add xd, xn, #imm12 (no shift)
bool IsAddImm64(uint32_t insn) { return (insn & 0xffc00000) == 0x91000000; }
uint32_t AddImm(uint32_t insn) { return (insn >> 10) & 0xfff; }

// ldr xt, [xn, #imm12*8]
bool IsLdrImm64(uint32_t insn) { return (insn & 0xffc00000) == 0xf9400000; }
uint32_t LdrOffset(uint32_t insn) { return ((insn >> 10) & 0xfff) * 8; }

bool IsBl(uint32_t insn) { return (insn & 0xfc000000) == 0x94000000; }
bool IsB(uint32_t insn) { return (insn & 0xfc000000) == 0x14000000; }
uint64_t BranchTarget(uint64_t pc, uint32_t insn) {
    return pc + (SignExtend(insn & 0x3ffffff, 26) << 2);
}

bool IsBeq(uint32_t insn) { return (insn & 0xff00001f) == 0x54000000; }
bool IsCbnzW2(uint32_t insn) { return (insn & 0xff00001f) == 0x35000002; }
uint64_t CbTarget(uint64_t pc, uint32_t insn) {
    return pc + (SignExtend((insn >> 5) & 0x7ffff, 19) << 2);
}
bool IsTbzW0Bit0(uint32_t insn) { return (insn & 0xfff8001f) == 0x36000000; }
bool IsTbnzW0Bit0(uint32_t insn) { return (insn & 0xfff8001f) == 0x37000000; }
uint64_t TbTarget(uint64_t pc, uint32_t insn) {
    return pc + (SignExtend((insn >> 5) & 0x3fff, 14) << 2);
}

// --- encoders --------------------------------------------------------------------------------

bool EncodeB(uint64_t pc, uint64_t target, uint32_t base, uint32_t* out) {
    const int64_t delta = static_cast<int64_t>(target - pc);
    if ((delta & 3) != 0 || delta < -(1LL << 27) || delta >= (1LL << 27)) return false;
    *out = base | static_cast<uint32_t>((delta >> 2) & 0x3ffffff);
    return true;
}

bool EncodeAdrp(uint64_t pc, uint64_t target, uint32_t rd, uint32_t* out) {
    const int64_t pages = static_cast<int64_t>((target & ~0xfffULL) - (pc & ~0xfffULL)) >> 12;
    if (pages < -(1LL << 20) || pages >= (1LL << 20)) return false;
    const uint32_t imm = static_cast<uint32_t>(pages) & 0x1fffff;
    *out = 0x90000000 | ((imm & 3) << 29) | ((imm >> 2) << 5) | rd;
    return true;
}

uint32_t EncodeLdr64(uint32_t rt, uint32_t rn, uint32_t offset) {
    return 0xf9400000 | ((offset / 8) << 10) | (rn << 5) | rt;
}
uint32_t EncodeStr64(uint32_t rt, uint32_t rn, uint32_t offset) {
    return 0xf9000000 | ((offset / 8) << 10) | (rn << 5) | rt;
}

// --- searches --------------------------------------------------------------------------------

// Address of a NUL-terminated string that starts at a string boundary, or 0.
uint64_t FindCString(const Image& img, const char* text) {
    const size_t len = strlen(text) + 1;  // include the terminator
    for (const auto& s : img.segments) {
        if (s.exec || s.size < len) continue;
        const uint8_t* begin = img.base + s.vaddr;
        const uint8_t* end = begin + s.size;
        for (const uint8_t* p = begin; p + len <= end;) {
            const void* hit = memmem(p, static_cast<size_t>(end - p), text, len);
            if (hit == nullptr) break;
            const auto* h = static_cast<const uint8_t*>(hit);
            if (h == begin || h[-1] == 0) return s.vaddr + static_cast<uint64_t>(h - begin);
            p = h + 1;
        }
    }
    return 0;
}

// Addresses of `add xd, xd, #lo12` instructions that complete an adrp to `target`.
std::vector<uint64_t> FindXrefs(const Image& img, uint64_t target) {
    std::vector<uint64_t> out;
    const uint64_t page = target & ~0xfffULL;
    const uint32_t lo = static_cast<uint32_t>(target & 0xfff);
    for (const auto& s : img.segments) {
        if (!s.exec) continue;
        for (uint64_t pc = s.vaddr; pc + 4 <= s.vaddr + s.size; pc += 4) {
            const uint32_t insn = At(img, pc);
            if (!IsAdrp(insn) || AdrpPage(pc, insn) != page) continue;
            const uint32_t reg = Rd(insn);
            for (uint64_t q = pc + 4; q < pc + 4 + 32 * 4 && q + 4 <= s.vaddr + s.size; q += 4) {
                const uint32_t add = At(img, q);
                if (IsAddImm64(add) && Rd(add) == reg && Rn(add) == reg && AddImm(add) == lo) {
                    out.push_back(q);
                    break;
                }
            }
        }
    }
    return out;
}

// Nearest preceding function entry (`bti c` or `paciasp`), searching at most `limit` bytes back.
uint64_t FunctionStart(const Image& img, uint64_t addr, uint64_t limit = 0x8000) {
    for (uint64_t pc = addr & ~3ULL; pc + limit > addr && IsCode(img, pc); pc -= 4) {
        const uint32_t insn = At(img, pc);
        if (insn == kBtiC) return pc;
        if (insn == kPaciasp) {
            if (pc >= 4 && IsCode(img, pc - 4) && At(img, pc - 4) == kBtiC) return pc - 4;
            return pc;
        }
        if (pc < 4) break;
    }
    return 0;
}

uint64_t SingleXrefFunction(const Image& img, const char* text, std::string* detail,
                            uint64_t* xref_out = nullptr) {
    const uint64_t str = FindCString(img, text);
    if (str == 0) {
        *detail = std::string("string not found: ") + text;
        return 0;
    }
    const std::vector<uint64_t> xrefs = FindXrefs(img, str);
    if (xrefs.size() != 1) {
        *detail = std::string("expected 1 xref, got ") + std::to_string(xrefs.size()) + ": " + text;
        return 0;
    }
    if (xref_out != nullptr) *xref_out = xrefs[0];
    const uint64_t fn = FunctionStart(img, xrefs[0]);
    if (fn == 0) *detail = std::string("function start not found: ") + text;
    return fn;
}

}  // namespace

Patch FindAdvStripPatch(const Image& img) {
    Patch p;
    p.name = "adv-strip";
    const uint64_t fn = SingleXrefFunction(img, "adv data modified: removal of lea uuids", &p.detail);
    if (fn == 0) return p;
    // The routine starts with: cmp w2, #0x2 / b.eq <mode 2> / cbnz w2, <return 0>
    for (uint64_t pc = fn; pc < fn + 0x100 && IsCode(img, pc + 8); pc += 4) {
        if (At(img, pc) != kCmpW2Imm2 || !IsBeq(At(img, pc + 4))) continue;
        const uint64_t at = pc + 8;
        const uint32_t insn = At(img, at);
        p.vaddr = at;
        p.expect = {insn};
        if (IsB(insn)) {
            p.state = State::AlreadyPatched;
            return p;
        }
        if (!IsCbnzW2(insn)) break;
        uint32_t b;
        if (!EncodeB(at, CbTarget(at, insn), 0x14000000, &b)) break;
        p.replace = {b};
        p.state = State::Found;
        p.detail = "fn " + Hex(fn);
        return p;
    }
    p.detail = "cmp/b.eq/cbnz w2 sequence not found in " + Hex(fn);
    return p;
}

Patch FindGattFilterPatch(const Image& img) {
    Patch p;
    p.name = "gatt-filter";
    uint64_t xref = 0;
    const uint64_t str = FindCString(img, "index:{} uuid:{}");
    if (str == 0) {
        p.detail = "string not found: index:{} uuid:{}";
        return p;
    }
    const std::vector<uint64_t> xrefs = FindXrefs(img, str);
    if (xrefs.size() != 1) {
        p.detail = "expected 1 xref for index:{} uuid:{}, got " + std::to_string(xrefs.size());
        return p;
    }
    xref = xrefs[0];
    // The UUID loop right after the xref calls a helper shaped like:
    //   ... bl <lea capable?> / tbz w0, #0, <check uuid> / mov w0, #1 ...
    // That call is the "LE Audio capable" gate; force it to true.
    uint64_t found = 0;
    State state = State::NotFound;
    for (uint64_t pc = xref; pc < xref + 0x200 && IsCode(img, pc); pc += 4) {
        const uint32_t insn = At(img, pc);
        if (!IsBl(insn)) continue;
        const uint64_t fn = BranchTarget(pc, insn);
        if (!IsCode(img, fn)) continue;
        const uint32_t entry = At(img, fn);
        if (entry != kBtiC && entry != kPaciasp) continue;
        for (uint64_t q = fn; q < fn + 0x40 && IsCode(img, q + 8); q += 4) {
            const uint32_t a = At(img, q);
            const uint32_t b = At(img, q + 4);
            bool match = IsTbzW0Bit0(b) && At(img, q + 8) == kMovW0Imm1;
            if (!match && IsTbnzW0Bit0(b)) {
                const uint64_t tgt = TbTarget(q + 4, b);
                match = IsCode(img, tgt) && At(img, tgt) == kMovW0Imm1;
            }
            if (!match) continue;
            if (IsBl(a) || a == kMovW0Imm1) {
                if (found != 0 && found != q) {
                    p.detail = "ambiguous gate helper";
                    return p;
                }
                found = q;
                state = IsBl(a) ? State::Found : State::AlreadyPatched;
            }
            break;
        }
    }
    if (found == 0) {
        p.detail = "gate helper not found after " + Hex(xref);
        return p;
    }
    p.vaddr = found;
    p.expect = {At(img, found)};
    p.state = state;
    if (state == State::Found) p.replace = {kMovW0Imm1};
    p.detail = "gate " + Hex(found);
    return p;
}

Patch FindVcpTimeoutPatch(const Image& img) {
    Patch p;
    p.name = "vcp-timeout";
    uint64_t xref = 0;
    const uint64_t fn = SingleXrefFunction(img, "Operation {} is taking too long for devices:",
                                           &p.detail, &xref);
    if (fn == 0) return p;

    // Instance pointer: adrp xA, page / ldr xB, [xA, #off] near the entry.
    uint64_t global = 0;
    uint32_t inst_reg = 0;
    uint64_t pc = fn;
    for (; pc < xref && IsCode(img, pc + 4); pc += 4) {
        const uint32_t a = At(img, pc);
        const uint32_t b = At(img, pc + 4);
        if (IsAdrp(a) && IsLdrImm64(b) && Rn(b) == Rd(a)) {
            global = AdrpPage(pc, a) + LdrOffset(b);
            inst_reg = Rd(b);
            break;
        }
    }
    if (global == 0) {
        p.detail = "instance global not found";
        return p;
    }
    // Operation list: ldr xN, [xB, #S+8] (first node) and add xB, xB, #S (sentinel).
    uint32_t node_reg = 32;
    uint32_t list_offset = 0;
    for (pc += 8; pc < xref && IsCode(img, pc + 4); pc += 4) {
        const uint32_t a = At(img, pc);
        const uint32_t b = At(img, pc + 4);
        if (IsLdrImm64(a) && Rn(a) == inst_reg && IsAddImm64(b) && Rd(b) == inst_reg &&
            Rn(b) == inst_reg && LdrOffset(a) == AddImm(b) + 8) {
            node_reg = Rd(a);
            list_offset = AddImm(b);
            break;
        }
    }
    if (node_reg >= 29 || node_reg == 8 || node_reg == 9 || node_reg == 0) {
        p.detail = "operation list access not found";
        return p;
    }

    // Patch starts right after the "taking too long" log call.
    uint64_t start = 0;
    for (pc = xref; pc < xref + 0x60 && IsCode(img, pc); pc += 4) {
        if (IsBl(At(img, pc))) {
            start = pc + 4;
            break;
        }
    }
    // The original path re-arms a 3000 ms alarm; resume right after that call.
    uint64_t resume = 0;
    for (pc = start; start != 0 && pc < start + 0x100 && IsCode(img, pc); pc += 4) {
        if (At(img, pc) != kMovW1Imm3000) continue;
        for (uint64_t q = pc + 4; q < pc + 0x20 && IsCode(img, q); q += 4) {
            if (IsBl(At(img, q))) {
                resume = q + 4;
                break;
            }
        }
        break;
    }
    if (start == 0 || resume == 0 || resume < start + 10 * 4) {
        p.detail = "log call / alarm re-arm not found";
        return p;
    }

    // StartQueueOperation(this)
    std::string queue_detail;
    const uint64_t start_queue = SingleXrefFunction(img, "Current operation_id: {}", &queue_detail);
    if (start_queue == 0 || start_queue == fn) {
        p.detail = start_queue == 0 ? queue_detail : "queue function collided with timeout handler";
        return p;
    }

    const uint32_t size_offset = list_offset + 0x10;
    if ((global & 7) != 0 || size_offset % 8 != 0 || size_offset >= 0x8000) {
        p.detail = "unexpected layout";
        return p;
    }

    std::vector<uint32_t> code(10);
    bool ok = EncodeAdrp(start, global, 8, &code[0]);                      // adrp x8, global
    code[1] = EncodeLdr64(0, 8, static_cast<uint32_t>(global & 0xfff));   // ldr x0, [x8, #lo]
    code[2] = 0xa9400000 | (8u << 10) | (node_reg << 5) | 9;              // ldp x9, x8, [xN]
    code[3] = EncodeStr64(8, 9, 8);                                        // str x8, [x9, #8]
    code[4] = EncodeStr64(9, 8, 0);                                        // str x9, [x8]
    code[5] = EncodeLdr64(8, 0, size_offset);                              // ldr x8, [x0, #size]
    code[6] = 0xd1000508;                                                  // sub x8, x8, #1
    code[7] = EncodeStr64(8, 0, size_offset);                              // str x8, [x0, #size]
    ok = ok && EncodeB(start + 8 * 4, start_queue, 0x94000000, &code[8]);  // bl StartQueueOperation
    ok = ok && EncodeB(start + 9 * 4, resume, 0x14000000, &code[9]);       // b resume
    if (!ok) {
        p.detail = "branch out of range";
        return p;
    }

    p.vaddr = start;
    p.expect.resize(code.size());
    for (size_t i = 0; i < code.size(); ++i) p.expect[i] = At(img, start + i * 4);
    p.detail = "fn " + Hex(fn) + " node x" + std::to_string(node_reg) + " list +" +
               Hex(list_offset) + " queue " + Hex(start_queue);
    // Already patched: our sequence, or the build-specific v1.1 module variant.
    const uint32_t first = At(img, start);
    const uint32_t second = At(img, start + 4);
    if (first == code[0] && IsLdrImm64(second) && Rn(second) == 8 &&
        LdrOffset(second) == (global & 0xfff)) {
        p.state = State::AlreadyPatched;
        return p;
    }
    p.replace = code;
    p.state = State::Found;
    return p;
}

Patch FindGameModePatch(const Image& img) {
    // ColorOS sets persist.bluetooth.gamemode while a game runs; the stack then forces a
    // sink+source GAME configuration, whose source ASE never starts without a recorder, so
    // the stream times out. The stack only reads the property: rename it in place so every
    // reader sees the "false" default.
    static const char kName[] = "persist.bluetooth.gamemode";
    static const char kRenamed[] = "persist.bluetooth.gamemod0";
    Patch p;
    p.name = "game-mode";
    p.code = false;
    uint64_t str = FindCString(img, kRenamed);
    const bool already = str != 0;
    if (!already) str = FindCString(img, kName);
    if (str == 0) {
        p.detail = "string not found";
        return p;
    }
    const uint64_t last = str + sizeof(kName) - 2;  // the trailing 'e'
    p.vaddr = last & ~3ULL;
    const uint32_t word = At(img, p.vaddr);
    p.expect = {word};
    p.detail = "string " + Hex(str);
    if (already) {
        p.state = State::AlreadyPatched;
        return p;
    }
    const unsigned shift = static_cast<unsigned>(last - p.vaddr) * 8;
    p.replace = {(word & ~(0xffu << shift)) | (static_cast<uint32_t>('0') << shift)};
    p.state = State::Found;
    return p;
}

std::vector<Patch> FindAllPatches(const Image& img) {
    return {FindAdvStripPatch(img), FindGattFilterPatch(img), FindVcpTimeoutPatch(img),
            FindGameModePatch(img)};
}

}  // namespace lea
