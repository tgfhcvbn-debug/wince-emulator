#include "arm_cpu.h"

#include <cstring>

namespace wince {

void ArmCpu::map_region(uint32_t base, uint32_t size) {
    MemoryRegion r;
    r.base = base;
    r.size = size;
    r.data.assign(size, 0);
    regions_.push_back(std::move(r));
}

MemoryRegion* ArmCpu::find_region(uint32_t addr, size_t len) {
    for (auto& r : regions_) {
        if (addr >= r.base && (addr - r.base) + len <= r.size) return &r;
    }
    return nullptr;
}

const MemoryRegion* ArmCpu::find_region(uint32_t addr, size_t len) const {
    for (const auto& r : regions_) {
        if (addr >= r.base && (addr - r.base) + len <= r.size) return &r;
    }
    return nullptr;
}

bool ArmCpu::write_bytes(uint32_t addr, const uint8_t* src, size_t len) {
    MemoryRegion* r = find_region(addr, len);
    if (!r) return false;
    std::memcpy(r->data.data() + (addr - r->base), src, len);
    return true;
}

uint8_t ArmCpu::read8(uint32_t addr) const {
    const MemoryRegion* r = find_region(addr, 1);
    if (!r) return 0;
    return r->data[addr - r->base];
}

void ArmCpu::write8(uint32_t addr, uint8_t val) {
    MemoryRegion* r = find_region(addr, 1);
    if (!r) return;
    r->data[addr - r->base] = val;
}

uint32_t ArmCpu::read32(uint32_t addr) const {
    const MemoryRegion* r = find_region(addr, 4);
    if (!r) return 0;
    const size_t off = addr - r->base;
    return static_cast<uint32_t>(r->data[off]) |
           (static_cast<uint32_t>(r->data[off + 1]) << 8) |
           (static_cast<uint32_t>(r->data[off + 2]) << 16) |
           (static_cast<uint32_t>(r->data[off + 3]) << 24);
}

void ArmCpu::write32(uint32_t addr, uint32_t val) {
    MemoryRegion* r = find_region(addr, 4);
    if (!r) return;
    const size_t off = addr - r->base;
    r->data[off] = static_cast<uint8_t>(val & 0xFF);
    r->data[off + 1] = static_cast<uint8_t>((val >> 8) & 0xFF);
    r->data[off + 2] = static_cast<uint8_t>((val >> 16) & 0xFF);
    r->data[off + 3] = static_cast<uint8_t>((val >> 24) & 0xFF);
}

static uint16_t read16_helper(const ArmCpu& cpu, uint32_t addr) {
    return static_cast<uint16_t>(cpu.read8(addr) | (static_cast<uint16_t>(cpu.read8(addr + 1)) << 8));
}

static void write16_helper(ArmCpu& cpu, uint32_t addr, uint16_t val) {
    cpu.write8(addr, static_cast<uint8_t>(val & 0xFF));
    cpu.write8(addr + 1, static_cast<uint8_t>((val >> 8) & 0xFF));
}

void ArmCpu::reset(uint32_t entry_pc, uint32_t sp) {
    regs_.fill(0);
    regs_[13] = sp;
    regs_[14] = 0x7000FFF0; // Sentinel return address
    regs_[15] = entry_pc;
    cpsr_ = 0x10;
    halted_ = false;
    executed_ = 0;
}

void ArmCpu::set_swi_handler(SwiHandler handler) {
    swi_handler_ = std::move(handler);
}

bool ArmCpu::check_cond(uint32_t cond) const {
    const bool N = (cpsr_ >> 31) & 1;
    const bool Z = (cpsr_ >> 30) & 1;
    const bool C = (cpsr_ >> 29) & 1;
    const bool V = (cpsr_ >> 28) & 1;
    switch (cond) {
        case 0x0: return Z;
        case 0x1: return !Z;
        case 0x2: return C;
        case 0x3: return !C;
        case 0x4: return N;
        case 0x5: return !N;
        case 0x6: return V;
        case 0x7: return !V;
        case 0x8: return C && !Z;
        case 0x9: return !C || Z;
        case 0xA: return N == V;
        case 0xB: return N != V;
        case 0xC: return !Z && (N == V);
        case 0xD: return Z || (N != V);
        case 0xE: return true;
        default: return false;
    }
}

void ArmCpu::update_nz(uint32_t val) {
    cpsr_ &= ~(3u << 30);
    if (val & 0x80000000u) cpsr_ |= (1u << 31);
    if (val == 0) cpsr_ |= (1u << 30);
}

static inline uint32_t ror32(uint32_t v, uint32_t n) {
    n &= 31u;
    if (n == 0) return v;
    return (v >> n) | (v << (32u - n));
}

static uint32_t apply_shift(uint32_t val, uint32_t type, uint32_t amount, bool reg_shift, bool& carry_out, bool carry_in) {
    carry_out = carry_in;
    if (!reg_shift && amount == 0) {
        switch (type) {
            case 0: return val; // LSL #0
            case 1: // LSR #32
                carry_out = (val >> 31) & 1u;
                return 0;
            case 2: // ASR #32
                carry_out = (val >> 31) & 1u;
                return carry_out ? 0xFFFFFFFFu : 0u;
            case 3: // RRX
                carry_out = val & 1u;
                return (val >> 1) | (carry_in ? 0x80000000u : 0u);
        }
    }
    if (amount == 0) return val;
    switch (type) {
        case 0: // LSL
            if (amount < 32) { carry_out = (val >> (32 - amount)) & 1u; return val << amount; }
            if (amount == 32) { carry_out = val & 1u; return 0; }
            carry_out = false; return 0;
        case 1: // LSR
            if (amount < 32) { carry_out = (val >> (amount - 1)) & 1u; return val >> amount; }
            if (amount == 32) { carry_out = (val >> 31) & 1u; return 0; }
            carry_out = false; return 0;
        case 2: // ASR
            if (amount < 32) { carry_out = (val >> (amount - 1)) & 1u; return static_cast<uint32_t>(static_cast<int32_t>(val) >> amount); }
            carry_out = (val >> 31) & 1u;
            return carry_out ? 0xFFFFFFFFu : 0u;
        case 3: { // ROR
            uint32_t r = amount & 31u;
            if (r == 0) { carry_out = (val >> 31) & 1u; return val; }
            uint32_t out = ror32(val, r);
            carry_out = (out >> 31) & 1u;
            return out;
        }
    }
    return val;
}

static void set_cv_add(uint32_t& cpsr, uint32_t a, uint32_t b, uint32_t r) {
    if (static_cast<uint64_t>(a) + b > 0xFFFFFFFFull) cpsr |= (1u << 29);
    else cpsr &= ~(1u << 29);
    if (((~(a ^ b)) & (a ^ r)) & 0x80000000u) cpsr |= (1u << 28);
    else cpsr &= ~(1u << 28);
}

static void set_cv_sub(uint32_t& cpsr, uint32_t a, uint32_t b, uint32_t r) {
    if (a >= b) cpsr |= (1u << 29);
    else cpsr &= ~(1u << 29);
    if (((a ^ b) & (a ^ r)) & 0x80000000u) cpsr |= (1u << 28);
    else cpsr &= ~(1u << 28);
}

int ArmCpu::run_steps(int max_steps) {
    int count = 0;
    while (count < max_steps && !halted_) {
        if (!step()) break;
        ++count;
    }
    return count;
}

bool ArmCpu::step() {
    if (halted_) return false;
    const uint32_t pc = regs_[15];
    if (!find_region(pc, 4)) {
        halted_ = true;
        return false;
    }

    const uint32_t insn = read32(pc);
    regs_[15] = pc + 4;
    ++executed_;

    auto read_r = [&](uint32_t r) -> uint32_t {
        return (r == 15) ? (pc + 8) : regs_[r];
    };

    if (!check_cond((insn >> 28) & 0xF)) {
        return true;
    }

    // SWI (HLE trampoline trap)
    if ((insn & 0x0F000000u) == 0x0F000000u) {
        if (swi_handler_) swi_handler_(insn & 0x00FFFFFFu, *this);
        return true;
    }

    // BX Rm
    if ((insn & 0x0FFFFFF0u) == 0x012FFF10u) {
        const uint32_t rm = insn & 0xF;
        regs_[15] = read_r(rm) & ~1u;
        return true;
    }

    // Branch / Branch with Link (B / BL)
    if ((insn & 0x0E000000u) == 0x0A000000u) {
        const int32_t off = (static_cast<int32_t>(insn << 8)) >> 6;
        if (insn & 0x01000000u) regs_[14] = pc + 4;
        regs_[15] = static_cast<uint32_t>(static_cast<int32_t>(pc + 8) + off);
        return true;
    }

    // MUL / MLA
    if ((insn & 0x0FC000F0u) == 0x00000090u) {
        const bool A = (insn >> 21) & 1u;
        const bool S = (insn >> 20) & 1u;
        const uint32_t rd = (insn >> 16) & 0xF;
        const uint32_t rn = (insn >> 12) & 0xF;
        const uint32_t rs = (insn >> 8) & 0xF;
        const uint32_t rm = insn & 0xF;
        uint32_t res = regs_[rm] * regs_[rs];
        if (A) res += regs_[rn];
        regs_[rd] = res;
        if (S) update_nz(res);
        return true;
    }

    // Long Multiply (UMULL / UMLAL / SMULL / SMLAL)
    if ((insn & 0x0F8000F0u) == 0x00800090u) {
        const bool U = (insn >> 22) & 1u; // 1 = signed (SMULL/SMLAL)
        const bool A = (insn >> 21) & 1u; // 1 = accumulate
        const bool S = (insn >> 20) & 1u;
        const uint32_t rdhi = (insn >> 16) & 0xF;
        const uint32_t rdlo = (insn >> 12) & 0xF;
        const uint32_t rs = (insn >> 8) & 0xF;
        const uint32_t rm = insn & 0xF;
        uint64_t res = 0;
        if (U) {
            int64_t prod = static_cast<int64_t>(static_cast<int32_t>(regs_[rm])) *
                           static_cast<int64_t>(static_cast<int32_t>(regs_[rs]));
            if (A) {
                uint64_t acc = (static_cast<uint64_t>(regs_[rdhi]) << 32) | regs_[rdlo];
                prod += static_cast<int64_t>(acc);
            }
            res = static_cast<uint64_t>(prod);
        } else {
            res = static_cast<uint64_t>(regs_[rm]) * static_cast<uint64_t>(regs_[rs]);
            if (A) {
                res += (static_cast<uint64_t>(regs_[rdhi]) << 32) | regs_[rdlo];
            }
        }
        regs_[rdlo] = static_cast<uint32_t>(res & 0xFFFFFFFFull);
        regs_[rdhi] = static_cast<uint32_t>((res >> 32) & 0xFFFFFFFFull);
        if (S) {
            cpsr_ &= ~(3u << 30);
            if (res >> 63) cpsr_ |= (1u << 31);
            if (res == 0) cpsr_ |= (1u << 30);
        }
        return true;
    }

    // Halfword and Signed Data Transfer (LDRH / STRH / LDRSB / LDRSH)
    if ((insn & 0x0E000090u) == 0x00000090u && ((insn >> 5) & 0x3) != 0) {
        const bool P = (insn >> 24) & 1u;
        const bool U = (insn >> 23) & 1u;
        const bool I = (insn >> 22) & 1u;
        const bool W = (insn >> 21) & 1u;
        const bool L = (insn >> 20) & 1u;
        const uint32_t rn = (insn >> 16) & 0xF;
        const uint32_t rd = (insn >> 12) & 0xF;
        const uint32_t sh = (insn >> 5) & 0x3;
        const uint32_t base = read_r(rn);
        const uint32_t off = I ? (((insn >> 4) & 0xF0u) | (insn & 0xFu)) : regs_[insn & 0xFu];
        const uint32_t target = U ? (base + off) : (base - off);
        const uint32_t ea = P ? target : base;
        if (L) {
            if (sh == 1) regs_[rd] = read16_helper(*this, ea);
            else if (sh == 2) regs_[rd] = static_cast<uint32_t>(static_cast<int32_t>(static_cast<int8_t>(read8(ea))));
            else if (sh == 3) regs_[rd] = static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(read16_helper(*this, ea))));
        } else {
            if (sh == 1) write16_helper(*this, ea, static_cast<uint16_t>(regs_[rd] & 0xFFFFu));
        }
        if (!P || W) regs_[rn] = target;
        return true;
    }

    // Block Data Transfer (LDM / STM)
    if ((insn & 0x0E000000u) == 0x08000000u) {
        const bool P = (insn >> 24) & 1;
        const bool U = (insn >> 23) & 1;
        const bool W = (insn >> 21) & 1;
        const bool L = (insn >> 20) & 1;
        const uint32_t rn = (insn >> 16) & 0xF;
        const uint16_t reglist = static_cast<uint16_t>(insn & 0xFFFFu);
        uint32_t base = regs_[rn];
        int count = 0;
        for (int i = 0; i < 16; ++i) if (reglist & (1u << i)) ++count;
        uint32_t addr = base;
        if (!U) addr = base - (count * 4) + (P ? 0 : 4);
        else if (P) addr = base + 4;
        for (int i = 0; i < 16; ++i) {
            if (!(reglist & (1u << i))) continue;
            if (L) {
                uint32_t v = read32(addr);
                regs_[i] = (i == 15) ? (v & ~1u) : v;
            } else {
                uint32_t v = (i == 15) ? (pc + 8) : regs_[i];
                write32(addr, v);
            }
            addr += 4;
        }
        if (W && !(L && (reglist & (1u << rn)))) {
            regs_[rn] = U ? (base + count * 4) : (base - count * 4);
        }
        return true;
    }

    // Single Data Transfer (LDR / STR, immediate or shifted register offset)
    if ((insn & 0x0C000000u) == 0x04000000u) {
        const bool I = (insn >> 25) & 1;
        const bool P = (insn >> 24) & 1;
        const bool U = (insn >> 23) & 1;
        const bool B = (insn >> 22) & 1;
        const bool W = (insn >> 21) & 1;
        const bool L = (insn >> 20) & 1;
        const uint32_t rn = (insn >> 16) & 0xF;
        const uint32_t rd = (insn >> 12) & 0xF;
        const uint32_t base = read_r(rn);
        uint32_t offset = 0;
        if (!I) {
            offset = insn & 0xFFFu;
        } else {
            uint32_t rm = regs_[insn & 0xFu];
            uint32_t stype = (insn >> 5) & 0x3u;
            uint32_t samount = (insn >> 7) & 0x1Fu;
            bool dummy = false;
            offset = apply_shift(rm, stype, samount, false, dummy, (cpsr_ >> 29) & 1u);
        }
        const uint32_t target = U ? (base + offset) : (base - offset);
        const uint32_t ea = P ? target : base;
        if (L) {
            uint32_t v = B ? read8(ea) : read32(ea);
            regs_[rd] = (rd == 15) ? (v & ~1u) : v;
        } else {
            uint32_t v = read_r(rd);
            if (B) write8(ea, static_cast<uint8_t>(v & 0xFF));
            else write32(ea, v);
        }
        if (!P || W) regs_[rn] = target;
        return true;
    }

    // Data Processing (with full barrel shifter & pc+8 reads)
    if ((insn & 0x0C000000u) == 0x00000000u) {
        const bool I = (insn >> 25) & 1;
        const uint32_t op = (insn >> 21) & 0xF;
        const bool S = (insn >> 20) & 1;
        const uint32_t rn = (insn >> 16) & 0xF;
        const uint32_t rd = (insn >> 12) & 0xF;
        const bool c_in = (cpsr_ >> 29) & 1u;
        bool shifter_c = c_in;
        uint32_t op1 = read_r(rn);
        uint32_t op2 = 0;
        if (I) {
            const uint32_t imm = insn & 0xFFu;
            const uint32_t rot = ((insn >> 8) & 0xFu) * 2u;
            op2 = ror32(imm, rot);
            if (rot != 0) shifter_c = (op2 >> 31) & 1u;
        } else {
            const bool reg_shift = (insn >> 4) & 1u;
            const uint32_t stype = (insn >> 5) & 0x3u;
            const uint32_t rm = read_r(insn & 0xFu);
            uint32_t samount = 0;
            if (reg_shift) {
                samount = regs_[(insn >> 8) & 0xFu] & 0xFFu;
                if (rn == 15) op1 = pc + 12;
            } else {
                samount = (insn >> 7) & 0x1Fu;
            }
            op2 = apply_shift(rm, stype, samount, reg_shift, shifter_c, c_in);
        }
        uint32_t res = 0;
        bool write_rd = true;
        switch (op) {
            case 0x0: res = op1 & op2; break;                  // AND
            case 0x1: res = op1 ^ op2; break;                  // EOR
            case 0x2: res = op1 - op2; break;                  // SUB
            case 0x3: res = op2 - op1; break;                  // RSB
            case 0x4: res = op1 + op2; break;                  // ADD
            case 0x5: res = op1 + op2 + (c_in ? 1u : 0u); break; // ADC
            case 0x6: res = op1 - op2 - (c_in ? 0u : 1u); break; // SBC
            case 0x7: res = op2 - op1 - (c_in ? 0u : 1u); break; // RSC
            case 0x8: res = op1 & op2; write_rd = false; break;  // TST
            case 0x9: res = op1 ^ op2; write_rd = false; break;  // TEQ
            case 0xA: res = op1 - op2; write_rd = false; break;  // CMP
            case 0xB: res = op1 + op2; write_rd = false; break;  // CMN
            case 0xC: res = op1 | op2; break;                  // ORR
            case 0xD: res = op2; break;                        // MOV
            case 0xE: res = op1 & ~op2; break;                 // BIC
            case 0xF: res = ~op2; break;                       // MVN
        }
        if (S) {
            update_nz(res);
            switch (op) {
                case 0x0: case 0x1: case 0x8: case 0x9:
                case 0xC: case 0xD: case 0xE: case 0xF:
                    if (shifter_c) cpsr_ |= (1u << 29);
                    else cpsr_ &= ~(1u << 29);
                    break;
                case 0x2: case 0xA:
                    set_cv_sub(cpsr_, op1, op2, res);
                    break;
                case 0x3:
                    set_cv_sub(cpsr_, op2, op1, res);
                    break;
                case 0x4: case 0xB:
                    set_cv_add(cpsr_, op1, op2, res);
                    break;
                case 0x5: {
                    uint64_t full = static_cast<uint64_t>(op1) + op2 + (c_in ? 1u : 0u);
                    if (full > 0xFFFFFFFFull) cpsr_ |= (1u << 29);
                    else cpsr_ &= ~(1u << 29);
                    break;
                }
                case 0x6: {
                    int64_t full = static_cast<int64_t>(op1) - op2 - (c_in ? 0u : 1u);
                    if (full >= 0) cpsr_ |= (1u << 29);
                    else cpsr_ &= ~(1u << 29);
                    break;
                }
                case 0x7: {
                    int64_t full = static_cast<int64_t>(op2) - op1 - (c_in ? 0u : 1u);
                    if (full >= 0) cpsr_ |= (1u << 29);
                    else cpsr_ &= ~(1u << 29);
                    break;
                }
            }
        }
        if (write_rd) regs_[rd] = (rd == 15) ? (res & ~1u) : res;
        return true;
    }

    return true;
}

}  // namespace wince
