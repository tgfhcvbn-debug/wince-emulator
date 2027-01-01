#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <vector>

namespace wince {

struct MemoryRegion {
    uint32_t base = 0;
    uint32_t size = 0;
    std::vector<uint8_t> data;
};

class ArmCpu {
public:
    using SwiHandler = std::function<void(uint32_t imm24, ArmCpu& cpu)>;

    void map_region(uint32_t base, uint32_t size);
    bool write_bytes(uint32_t addr, const uint8_t* src, size_t len);
    uint32_t read32(uint32_t addr) const;
    void write32(uint32_t addr, uint32_t val);
    uint8_t read8(uint32_t addr) const;
    void write8(uint32_t addr, uint8_t val);

    void reset(uint32_t entry_pc, uint32_t sp);
    void set_swi_handler(SwiHandler handler);

    int run_steps(int max_steps);
    bool step();

    uint32_t reg(int idx) const { return regs_[idx & 0xF]; }
    void set_reg(int idx, uint32_t val) { regs_[idx & 0xF] = val; }
    uint32_t cpsr() const { return cpsr_; }
    bool halted() const { return halted_; }
    void halt() { halted_ = true; }
    uint64_t executed() const { return executed_; }

private:
    bool check_cond(uint32_t cond) const;
    void update_nz(uint32_t val);
    MemoryRegion* find_region(uint32_t addr, size_t len);
    const MemoryRegion* find_region(uint32_t addr, size_t len) const;

    std::array<uint32_t, 16> regs_{};
    uint32_t cpsr_ = 0x10;
    bool halted_ = false;
    uint64_t executed_ = 0;
    std::vector<MemoryRegion> regions_;
    SwiHandler swi_handler_;
};

}  // namespace wince
