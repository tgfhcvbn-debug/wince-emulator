#include "unicorn_backend.h"

#ifdef WINCE_USE_UNICORN
#include <unicorn/unicorn.h>
#endif

namespace wince {

UnicornBackend::UnicornBackend() = default;

UnicornBackend::~UnicornBackend() {
#ifdef WINCE_USE_UNICORN
    if (uc_) {
        uc_close(static_cast<uc_engine*>(uc_));
        uc_ = nullptr;
    }
#endif
}

bool UnicornBackend::available() const {
#ifdef WINCE_USE_UNICORN
    return true;
#else
    return false;
#endif
}

bool UnicornBackend::init(HleRuntime& hle) {
    hle_ = &hle;
#ifdef WINCE_USE_UNICORN
    uc_engine* uc = nullptr;
    if (uc_open(UC_ARCH_ARM, UC_MODE_ARM, &uc) != UC_ERR_OK) return false;
    uc_ = uc;
    // Map trampoline region; UC_HOOK_CODE intercepts all 500 system imports
    uc_mem_map(uc, kTrampolineBase, kTrampolineSize, UC_PROT_ALL);
    uc_hook h_code = 0;
    uc_hook_add(
        uc, &h_code, UC_HOOK_CODE,
        reinterpret_cast<void*>(+[](uc_engine* engine, uint64_t addr, uint32_t, void* user_data) {
            auto* self = static_cast<UnicornBackend*>(user_data);
            if (!self || !self->hle_) return;
            uint32_t idx = static_cast<uint32_t>((addr - kTrampolineBase) / kTrampolineStride);
            // Redirect return via LR
            uint32_t lr = 0;
            uc_reg_read(engine, UC_ARM_REG_LR, &lr);
            ArmCpu temp;
            uint32_t r0 = 0, r1 = 0, r2 = 0, r3 = 0;
            uc_reg_read(engine, UC_ARM_REG_R0, &r0);
            uc_reg_read(engine, UC_ARM_REG_R1, &r1);
            uc_reg_read(engine, UC_ARM_REG_R2, &r2);
            uc_reg_read(engine, UC_ARM_REG_R3, &r3);
            temp.set_reg(0, r0); temp.set_reg(1, r1); temp.set_reg(2, r2); temp.set_reg(3, r3);
            self->hle_->dispatch_swi(idx, temp);
            uint32_t out_r0 = temp.reg(0);
            uc_reg_write(engine, UC_ARM_REG_R0, &out_r0);
            uc_reg_write(engine, UC_ARM_REG_PC, &lr);
        }),
        this, kTrampolineBase, kTrampolineBase + kTrampolineSize - 1
    );
    return true;
#else
    return false;
#endif
}

bool UnicornBackend::map_memory(uint32_t base, uint32_t size, const uint8_t* data, size_t len) {
#ifdef WINCE_USE_UNICORN
    if (!uc_) return false;
    uint32_t aligned = (size + 0xFFFu) & ~0xFFFu;
    if (uc_mem_map(static_cast<uc_engine*>(uc_), base, aligned, UC_PROT_ALL) != UC_ERR_OK) return false;
    if (data && len > 0) {
        return uc_mem_write(static_cast<uc_engine*>(uc_), base, data, len) == UC_ERR_OK;
    }
    return true;
#else
    (void)base; (void)size; (void)data; (void)len;
    return false;
#endif
}

bool UnicornBackend::set_regs(uint32_t pc, uint32_t sp, uint32_t lr) {
#ifdef WINCE_USE_UNICORN
    if (!uc_) return false;
    auto* uc = static_cast<uc_engine*>(uc_);
    uc_reg_write(uc, UC_ARM_REG_PC, &pc);
    uc_reg_write(uc, UC_ARM_REG_SP, &sp);
    uc_reg_write(uc, UC_ARM_REG_LR, &lr);
    return true;
#else
    (void)pc; (void)sp; (void)lr;
    return false;
#endif
}

int UnicornBackend::run_instructions(uint64_t count, std::string& out_status) {
#ifdef WINCE_USE_UNICORN
    if (!uc_) {
        out_status = "Unicorn 미초기화";
        return 0;
    }
    auto* uc = static_cast<uc_engine*>(uc_);
    uint32_t pc = 0;
    uc_reg_read(uc, UC_ARM_REG_PC, &pc);
    uc_err err = uc_emu_start(uc, pc, 0x7000FFF0u, 0, count);
    uc_reg_read(uc, UC_ARM_REG_PC, &pc);
    out_status = std::string("Unicorn err=") + uc_strerror(err) + " PC=0x" + std::to_string(pc);
    return static_cast<int>(count);
#else
    (void)count;
    out_status = "Unicorn 비활성 (USE_UNICORN=OFF, 내장 인터프리터 사용)";
    return 0;
#endif
}

}  // namespace wince
