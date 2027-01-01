#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "arm_cpu.h"
#include "hle_runtime.h"

namespace wince {

struct LoadedModule {
    bool valid = false;
    std::string name;
    std::string error;
    uint16_t machine = 0;
    uint16_t subsystem = 0;
    uint32_t preferred_base = 0;
    uint32_t loaded_base = 0;
    uint32_t entry_rva = 0;
    uint32_t size_of_image = 0;
    int relocations_applied = 0;
    int imports_bound_dll = 0;
    int imports_bound_hle = 0;
    std::map<uint16_t, uint32_t> exports_by_ordinal;
    std::map<std::string, uint32_t> exports_by_name;
};

class MultiModuleLoader {
public:
    LoadedModule load_pe32(const std::string& name, const uint8_t* data, size_t size,
                           uint32_t force_base, ArmCpu& cpu, const HleRuntime& hle);
    bool bind_imports(LoadedModule& target, const uint8_t* data, size_t size,
                      ArmCpu& cpu, const HleRuntime& hle);

    const std::map<std::string, LoadedModule>& modules() const { return modules_; }

private:
    std::map<std::string, LoadedModule> modules_;
};

}  // namespace wince
