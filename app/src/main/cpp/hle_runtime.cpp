#include "hle_runtime.h"

#include <algorithm>
#include <cctype>

#include "generated_imports.h"

namespace wince {
namespace {

std::string to_lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

}  // namespace

HleRuntime::HleRuntime(int width, int height)
    : width_(width), height_(height), fb_(static_cast<size_t>(width) * height, 0xFF787800) {
    fill_rect(0, height_ - 26, width_, 26, 0xFFC0C0C0);
    fill_rect(2, height_ - 23, 56, 20, 0xFFE0E0E0);
}

void HleRuntime::set_storage_root(const std::string& android_root) {
    storage_root_ = android_root;
}

std::string HleRuntime::map_wince_path(const std::string& wince_path) const {
    std::string p = wince_path;
    std::replace(p.begin(), p.end(), '\\', '/');
    std::string low = to_lower(p);
    const std::string prefixes[] = {"/storagecard/", "/residentflash/", "/sdmmc/", "/nand/"};
    for (const auto& pre : prefixes) {
        if (low.rfind(pre, 0) == 0) {
            return storage_root_ + "/" + p.substr(pre.size());
        }
    }
    if (!p.empty() && p[0] == '/') return storage_root_ + p;
    return storage_root_ + "/" + p;
}

void HleRuntime::log_once_or_summary(const std::string& key, const std::string& detail) {
    const uint64_t count = ++call_counts_[key];
    if (count == 1 || count == 10 || count == 100 || count == 1000) {
        if (logs_.size() > 256) logs_.erase(logs_.begin());
        logs_.push_back(detail + " (calls=" + std::to_string(count) + ")");
    }
}

void HleRuntime::fill_rect(int x, int y, int w, int h, uint32_t argb) {
    const int x0 = std::clamp(x, 0, width_);
    const int y0 = std::clamp(y, 0, height_);
    const int x1 = std::clamp(x + w, 0, width_);
    const int y1 = std::clamp(y + h, 0, height_);
    for (int row = y0; row < y1; ++row) {
        for (int col = x0; col < x1; ++col) {
            fb_[static_cast<size_t>(row) * width_ + col] = argb;
        }
    }
}

void HleRuntime::install_trampolines(ArmCpu& cpu) {
    cpu.map_region(kTrampolineBase, kTrampolineSize);
    for (size_t i = 0; i < kSystemImportCount; ++i) {
        const uint32_t addr = kTrampolineBase + static_cast<uint32_t>(i) * kTrampolineStride;
        cpu.write32(addr, 0xEF000000u | static_cast<uint32_t>(i)); // SWI #i
        cpu.write32(addr + 4, 0xE12FFF1Eu);                        // BX LR
    }
    cpu.write32(0x7000FFF0u, 0xEF00FFFFu);
    cpu.write32(0x7000FFF4u, 0xE12FFF1Eu);
    // WinCE kernel API trap region (0xF0000000 - 0xF0010000)
    cpu.map_region(0xF0000000u, 0x00010000u);
    for (uint32_t off = 0; off < 0x00010000u; off += 4) {
        cpu.write32(0xF0000000u + off, 0xE12FFF1Eu); // safe BX LR stub
    }
}

uint32_t HleRuntime::lookup_trampoline(const std::string& dll, bool by_ordinal, uint16_t ord, const std::string& name) const {
    const std::string dll_l = to_lower(dll);
    for (size_t i = 0; i < kSystemImportCount; ++i) {
        const auto& e = kSystemImports[i];
        if (dll_l != e.dll) continue;
        if (by_ordinal && e.by_ordinal && e.ordinal == ord) {
            return kTrampolineBase + static_cast<uint32_t>(i) * kTrampolineStride;
        }
        if (!by_ordinal && !e.by_ordinal && name == e.label) {
            return kTrampolineBase + static_cast<uint32_t>(i) * kTrampolineStride;
        }
    }
    return 0x7000FFF0u;
}

void HleRuntime::dispatch_swi(uint32_t imm24, ArmCpu& cpu) {
    if (imm24 == 0xFFFFu) {
        cpu.halt();
        log_once_or_summary("SENTINEL", "HLE: 엔트리포인트 반환 / 종료");
        return;
    }
    if (imm24 >= kSystemImportCount) {
        log_once_or_summary("UNKNOWN", "TRAP: unknown SWI 0x" + std::to_string(imm24));
        return;
    }

    const auto& e = kSystemImports[imm24];
    const std::string key = std::string(e.dll) + "!" + e.label;

    // Minimal startup stubs (safe return values)
    if (key == "coredll.dll!ORD#516") { // GetLastError
        cpu.set_reg(0, last_error_);
        log_once_or_summary(key, "GetLastError -> " + std::to_string(last_error_));
        return;
    }
    if (key == "coredll.dll!ORD#517") { // SetLastError
        last_error_ = cpu.reg(0);
        log_once_or_summary(key, "SetLastError(" + std::to_string(last_error_) + ")");
        return;
    }
    if (key == "coredll.dll!ORD#520") { // TlsCall(p1, p2)
        const uint32_t func = cpu.reg(0);
        const uint32_t arg = cpu.reg(1);
        if (func == 0) { // TLS_FUNCALLOC
            if (next_tls_ >= 64) {
                cpu.set_reg(0, 0xFFFFFFFFu);
                log_once_or_summary(key, "TlsCall(ALLOC) -> FULL");
            } else {
                uint32_t slot = next_tls_++;
                tls_slots_[slot] = 0;
                cpu.set_reg(0, slot);
                log_once_or_summary(key, "TlsCall(ALLOC) -> slot=" + std::to_string(slot));
            }
        } else { // TLS_FUNCFREE
            tls_slots_.erase(arg);
            cpu.set_reg(0, 1);
            log_once_or_summary(key, "TlsCall(FREE, " + std::to_string(arg) + ") -> 1");
        }
        return;
    }
    if (key == "coredll.dll!ORD#15") { // TlsGetValue
        auto it = tls_slots_.find(cpu.reg(0));
        uint32_t v = (it != tls_slots_.end()) ? it->second : 0u;
        cpu.set_reg(0, v);
        log_once_or_summary(key, "TlsGetValue(" + std::to_string(cpu.reg(0)) + ")");
        return;
    }
    if (key == "coredll.dll!ORD#16") { // TlsSetValue
        tls_slots_[cpu.reg(0)] = cpu.reg(1);
        cpu.set_reg(0, 1);
        log_once_or_summary(key, "TlsSetValue(" + std::to_string(cpu.reg(0)) + ", val)");
        return;
    }
    if (key == "coredll.dll!ORD#2" || key == "coredll.dll!ORD#4" || key == "coredll.dll!ORD#5") {
        // InitializeCriticalSection / EnterCriticalSection / LeaveCriticalSection (single-threaded no-op)
        cpu.set_reg(0, 1);
        log_once_or_summary(key, "CriticalSection(" + std::string(e.label) + ")");
        return;
    }
    if (key == "coredll.dll!ORD#33") { // LocalAlloc (bump allocator)
        uint32_t size = (cpu.reg(1) + 15u) & ~15u;
        if (next_heap_ + size <= heap_limit_) {
            uint32_t ptr = next_heap_;
            next_heap_ += size;
            cpu.set_reg(0, ptr);
            log_once_or_summary(key, "LocalAlloc(" + std::to_string(size) + ") -> 0x" + std::to_string(ptr));
            return;
        }
    }

    cpu.set_reg(0, 0);
    log_once_or_summary(key, "TRAP: " + key + " -> R0=0 (stub)");
}

}  // namespace wince
