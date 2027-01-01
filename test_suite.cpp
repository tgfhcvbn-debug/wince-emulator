#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include "app/src/main/cpp/arm_cpu.h"
#include "app/src/main/cpp/hle_runtime.h"
#include "app/src/main/cpp/pe_loader.h"

static std::vector<uint8_t> read_file(const std::string& path) {
    std::ifstream ifs(path, std::ios::binary);
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
}

int main(int argc, char** argv) {
    if (argc < 3) {
        std::cerr << "Usage: ./test_suite <SE_dir_or_mfcce400.dll> <iNavi.exe> [gps.exe] [KMorph.dll] [Parsing.dll] [MVoice.dll]\n";
        return 1;
    }
    wince::ArmCpu cpu;
    wince::HleRuntime hle;
    wince::MultiModuleLoader loader;
    cpu.map_region(0x01000000u, 0x00200000u); // stack
    cpu.map_region(0x02000000u, 0x04000000u); // 64 MB heap
    hle.install_trampolines(cpu);
    cpu.set_swi_handler([&](uint32_t imm24, wince::ArmCpu& c) { hle.dispatch_swi(imm24, c); });

    uint32_t next_dll_base = 0x00900000u;
    struct Pending { wince::LoadedModule mod; std::vector<uint8_t> bytes; };
    std::vector<Pending> loaded;

    for (int i = 1; i < argc; ++i) {
        std::string full = argv[i];
        std::string name = full.substr(full.find_last_of("/\\") + 1);
        auto bytes = read_file(full);
        if (bytes.empty()) {
            std::cerr << "[SKIP] cannot read: " << full << "\n";
            continue;
        }
        bool is_exe = (name.size() >= 4 && (name.substr(name.size() - 4) == ".exe" || name.substr(name.size() - 4) == ".EXE"));
        uint32_t base = is_exe ? 0x00010000u : next_dll_base;
        if (!is_exe) next_dll_base += 0x00200000u;
        if (name == "gps.exe") base = 0x01600000u;
        auto mod = loader.load_pe32(name, bytes.data(), bytes.size(), base, cpu, hle);
        loaded.push_back({mod, std::move(bytes)});
    }

    for (auto& item : loaded) {
        if (!item.mod.valid) continue;
        loader.bind_imports(item.mod, item.bytes.data(), item.bytes.size(), cpu, hle);
        std::cout << "[" << item.mod.name << "] base=0x" << std::hex << item.mod.loaded_base
                  << " reloc=" << std::dec << item.mod.relocations_applied
                  << " exports=" << item.mod.exports_by_ordinal.size()
                  << " dllBind=" << item.mod.imports_bound_dll
                  << " hleBind=" << item.mod.imports_bound_hle << "\n";
    }
    return 0;
}
