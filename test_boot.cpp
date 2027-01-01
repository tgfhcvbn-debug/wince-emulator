#include <fstream>
#include <iostream>
#include <vector>

#include "app/src/main/cpp/arm_cpu.h"
#include "app/src/main/cpp/hle_runtime.h"
#include "app/src/main/cpp/pe_loader.h"

static std::vector<uint8_t> read_file(const char* path) {
    std::ifstream ifs(path, std::ios::binary);
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
}

int main(int argc, char** argv) {
    if (argc < 3) {
        std::cerr << "Usage: ./test_boot <mfcce400.dll> <iNavi.exe> [steps]\n";
        return 1;
    }
    const auto mfc_bytes = read_file(argv[1]);
    const auto exe_bytes = read_file(argv[2]);
    const int steps = (argc >= 4) ? std::stoi(argv[3]) : 5000;

    wince::ArmCpu cpu;
    wince::HleRuntime hle;
    wince::MultiModuleLoader loader;

    cpu.map_region(0x01000000u, 0x00200000u); // stack
    cpu.map_region(0x02000000u, 0x04000000u); // 64 MB heap
    hle.install_trampolines(cpu);
    cpu.set_swi_handler([&](uint32_t imm24, wince::ArmCpu& c) { hle.dispatch_swi(imm24, c); });

    auto mfc = loader.load_pe32("mfcce400.dll", mfc_bytes.data(), mfc_bytes.size(), 0x00900000u, cpu, hle);
    auto exe = loader.load_pe32("iNavi.exe", exe_bytes.data(), exe_bytes.size(), 0x00010000u, cpu, hle);
    loader.bind_imports(mfc, mfc_bytes.data(), mfc_bytes.size(), cpu, hle);
    loader.bind_imports(exe, exe_bytes.data(), exe_bytes.size(), cpu, hle);

    std::cout << "[mfcce400.dll] valid=" << mfc.valid << " reloc=" << mfc.relocations_applied << "\n";
    std::cout << "[iNavi.exe]    valid=" << exe.valid << " dllBind=" << exe.imports_bound_dll << " hleBind=" << exe.imports_bound_hle << "\n";

    cpu.reset(exe.loaded_base + exe.entry_rva, 0x011FF000u);
    const int ran = cpu.run_steps(steps);
    std::cout << "Executed " << ran << " ARM instructions | PC=0x" << std::hex << cpu.reg(15) << " SP=0x" << cpu.reg(13) << std::dec << "\n";
    std::cout << "Deduplicated HLE log:\n";
    for (const auto& l : hle.logs()) {
        std::cout << "  " << l << "\n";
    }
    return 0;
}
