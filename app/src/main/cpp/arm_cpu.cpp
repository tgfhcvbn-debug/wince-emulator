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

static uint32_t ror32(uint32_t v, uint32_t n) {
    if (n == 0) return v;
    return (v >> n) | (v << (32 - n));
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
        regs_[15] = regs_[rm] & ~1u;
        return true;
    }

    // Branch / Branch with Link (B / BL)
    if ((insn & 0x0E000000u) == 0x0A000000u) {
        const int32_t off = (static_cast<int32_t>(insn << 8)) >> 6;
        if (insn & 0x01000000u) regs_[14] = pc + 4;
        regs_[15] = static_cast<uint32_t>(static_cast<int32_t>(pc + 8) + off);
        return true;
    }

    // Block Data Transfer (LDM / STM, e.g. STMFD SP!, {...})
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
        if (W) {
            regs_[rn] = U ? (base + count * 4) : (base - count * 4);
        }
        return true;
    }

    // Single Data Transfer (LDR / STR, immediate offset)
    if ((insn & 0x0C000000u) == 0x04000000u) {
        const bool I = (insn >> 25) & 1;
        const bool P = (insn >> 24) & 1;
        const bool U = (insn >> 23) & 1;
        const bool B = (insn >> 22) & 1;
        const bool W = (insn >> 21) & 1;
        const bool L = (insn >> 20) & 1;
        const uint32_t rn = (insn >> 16) & 0xF;
        const uint32_t rd = (insn >> 12) & 0xF;
        const uint32_t base = (rn == 15) ? (pc + 8) : regs_[rn];
        const uint32_t offset = I ? regs_[insn & 0xF] : (insn & 0xFFFu);
        const uint32_t target = U ? (base + offset) : (base - offset);
        const uint32_t ea = P ? target : base;
        if (L) {
            uint32_t v = B ? read8(ea) : read32(ea);
            regs_[rd] = (rd == 15) ? (v & ~1u) : v;
        } else {
            uint32_t v = (rd == 15) ? (pc + 8) : regs_[rd];
            if (B) write8(ea, static_cast<uint8_t>(v & 0xFF));
            else write32(ea, v);
        }
        if (!P || W) regs_[rn] = target;
        return true;
    }

    // Data Processing (MOV, ADD, SUB, CMP, ORR, AND, BIC, EOR, MVN, TST)
    if ((insn & 0x0C000000u) == 0x00000000u) {
        const bool I = (insn >> 25) & 1;
        const uint32_t op = (insn >> 21) & 0xF;
        const bool S = (insn >> 20) & 1;
        const uint32_t rn = (insn >> 16) & 0xF;
        const uint32_t rd = (insn >> 12) & 0xF;
        const uint32_t op1 = (rn == 15) ? (pc + 8) : regs_[rn];
        uint32_t op2 = 0;
        if (I) {
            const uint32_t imm = insn & 0xFFu;
            const uint32_t rot = ((insn >> 8) & 0xFu) * 2u;
            op2 = ror32(imm, rot);
        } else {
            op2 = regs_[insn & 0xF];
        }
        uint32_t res = 0;
        bool write_rd = true;
        switch (op) {
            case 0x0: res = op1 & op2; break;
            case 0x1: res = op1 ^ op2; break;
            case 0x2: res = op1 - op2; break;
            case 0x3: res = op2 - op1; break;                   // RSB
            case 0x4: res = op1 + op2; break;
            case 0x8: res = op1 & op2; write_rd = false; break; // TST
            case 0x9: res = op1 ^ op2; write_rd = false; break; // TEQ
            case 0xA: res = op1 - op2; write_rd = false; break; // CMP
            case 0xB: res = op1 + op2; write_rd = false; break; // CMN
            case 0xC: res = op1 | op2; break;
            case 0xD: res = op2; break;
            case 0xE: res = op1 & ~op2; break;
            case 0xF: res = ~op2; break;
            default: write_rd = false; break;
        }
        if (S) {
            update_nz(res);
            if (op == 0x2 || op == 0xA) {
                if (op1 >= op2) cpsr_ |= (1u << 29);
                else cpsr_ &= ~(1u << 29);
            } else if (op == 0x3) {
                if (op2 >= op1) cpsr_ |= (1u << 29);
                else cpsr_ &= ~(1u << 29);
            } else if (op == 0x4 || op == 0xB) {
                if (static_cast<uint64_t>(op1) + op2 > 0xFFFFFFFFull) cpsr_ |= (1u << 29);
                else cpsr_ &= ~(1u << 29);
            }
        }
        if (write_rd) regs_[rd] = res;
        return true;
    }

    return true;
}

}  // namespace wince
