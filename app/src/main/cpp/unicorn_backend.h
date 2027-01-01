#pragma once

#include <cstdint>
#include <string>

#include "hle_runtime.h"

namespace wince {

class UnicornBackend {
public:
    UnicornBackend();
    ~UnicornBackend();

    bool available() const;
    bool init(HleRuntime& hle);
    bool map_memory(uint32_t base, uint32_t size, const uint8_t* data, size_t len);
    bool set_regs(uint32_t pc, uint32_t sp, uint32_t lr);
    int run_instructions(uint64_t count, std::string& out_status);

private:
#ifdef WINCE_USE_UNICORN
    void* uc_ = nullptr;
#endif
    HleRuntime* hle_ = nullptr;
};

}  // namespace wince
