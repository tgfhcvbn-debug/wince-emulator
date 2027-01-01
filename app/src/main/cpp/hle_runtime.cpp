#include "hle_runtime.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <sstream>
#include <vector>

#include "generated_imports.h"

namespace wince {
namespace {

std::string to_lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

uint32_t read_u16_str_to_ascii(const ArmCpu& cpu, uint32_t addr, std::string& out, size_t max_chars = 128) {
    out.clear();
    if (!addr) return 0;
    size_t i = 0;
    for (; i < max_chars; ++i) {
        uint16_t ch = static_cast<uint16_t>(cpu.read8(addr + static_cast<uint32_t>(i * 2)) |
                                            (cpu.read8(addr + static_cast<uint32_t>(i * 2 + 1)) << 8));
        if (ch == 0) break;
        out.push_back(ch < 128 ? static_cast<char>(ch) : '?');
    }
    return static_cast<uint32_t>(i);
}

void write_ascii_to_u16(ArmCpu& cpu, uint32_t addr, const std::string& s, uint32_t max_chars) {
    if (!addr || max_chars == 0) return;
    size_t n = std::min<size_t>(s.size(), max_chars - 1);
    for (size_t i = 0; i < n; ++i) {
        cpu.write8(addr + static_cast<uint32_t>(i * 2), static_cast<uint8_t>(s[i]));
        cpu.write8(addr + static_cast<uint32_t>(i * 2 + 1), 0);
    }
    cpu.write8(addr + static_cast<uint32_t>(n * 2), 0);
    cpu.write8(addr + static_cast<uint32_t>(n * 2 + 1), 0);
}

}  // namespace

HleRuntime::HleRuntime(int width, int height)
    : width_(width), height_(height), fb_(static_cast<size_t>(width) * height, 0xFF787800) {
    // Note: 0xFF787800 renders as Windows CE teal (#007878) on Android little-endian ARGB_8888.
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

    auto bump_alloc = [&](uint32_t raw_size, bool zero_init) -> uint32_t {
        uint32_t size = (raw_size + 15u) & ~15u;
        if (size == 0) size = 16u;
        if (next_heap_ + size > heap_limit_) return 0u;
        uint32_t ptr = next_heap_;
        next_heap_ += size;
        if (zero_init) {
            for (uint32_t i = 0; i < size; ++i) cpu.write8(ptr + i, 0);
        }
        heap_sizes_[ptr] = raw_size;
        return ptr;
    };

    // --- Last Error ---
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

    // --- TLS ---
    if (key == "coredll.dll!ORD#520") { // TlsCall(p1, p2)
        const uint32_t func = cpu.reg(0);
        const uint32_t arg = cpu.reg(1);
        if (func == 0) {
            if (next_tls_ >= 64) {
                cpu.set_reg(0, 0xFFFFFFFFu);
                log_once_or_summary(key, "TlsCall(ALLOC) -> FULL");
            } else {
                uint32_t slot = next_tls_++;
                tls_slots_[slot] = 0;
                cpu.set_reg(0, slot);
                log_once_or_summary(key, "TlsCall(ALLOC) -> slot=" + std::to_string(slot));
            }
        } else {
            tls_slots_.erase(arg);
            cpu.set_reg(0, 1);
            log_once_or_summary(key, "TlsCall(FREE, " + std::to_string(arg) + ") -> 1");
        }
        return;
    }
    if (key == "coredll.dll!ORD#15") { // TlsGetValue
        auto it = tls_slots_.find(cpu.reg(0));
        cpu.set_reg(0, (it != tls_slots_.end()) ? it->second : 0u);
        log_once_or_summary(key, "TlsGetValue -> 0x" + std::to_string(cpu.reg(0)));
        return;
    }
    if (key == "coredll.dll!ORD#16") { // TlsSetValue
        tls_slots_[cpu.reg(0)] = cpu.reg(1);
        cpu.set_reg(0, 1);
        log_once_or_summary(key, "TlsSetValue");
        return;
    }

    // --- CriticalSection / Sync ---
    if (key == "coredll.dll!ORD#2" || key == "coredll.dll!ORD#4" || key == "coredll.dll!ORD#5") {
        cpu.set_reg(0, 1);
        log_once_or_summary(key, "CriticalSection(" + std::string(e.label) + ")");
        return;
    }
    if (key == "coredll.dll!ORD#553") { // CloseHandle
        cpu.set_reg(0, 1);
        log_once_or_summary(key, "CloseHandle -> 1");
        return;
    }
    if (key == "coredll.dll!ORD#706") { // GetActiveWindow
        cpu.set_reg(0, 0);
        log_once_or_summary(key, "GetActiveWindow -> NULL");
        return;
    }
    if (key == "coredll.dll!ORD#555") { // CreateMutexW
        std::string mname;
        read_u16_str_to_ascii(cpu, cpu.reg(2), mname);
        last_error_ = 0; // not already exists
        cpu.set_reg(0, 0x10001001u); // fake valid handle
        log_once_or_summary(key, "CreateMutexW(\"" + mname + "\") -> 0x10001001");
        return;
    }

    // --- Heap / Memory ---
    if (key == "coredll.dll!ORD#44") { // HeapCreate
        cpu.set_reg(0, 0x02000000u);
        log_once_or_summary(key, "HeapCreate -> 0x02000000");
        return;
    }
    if (key == "coredll.dll!ORD#45") { // HeapDestroy
        cpu.set_reg(0, 1);
        log_once_or_summary(key, "HeapDestroy -> 1");
        return;
    }
    if (key == "coredll.dll!ORD#46") { // HeapAlloc(hHeap, dwFlags, dwBytes)
        uint32_t sz = cpu.reg(2);
        uint32_t ptr = bump_alloc(sz, (cpu.reg(1) & 0x8u) != 0);
        cpu.set_reg(0, ptr);
        log_once_or_summary(key, "HeapAlloc(" + std::to_string(sz) + ") -> 0x" + std::to_string(ptr));
        return;
    }
    if (key == "coredll.dll!ORD#49") { // HeapFree
        cpu.set_reg(0, 1);
        log_once_or_summary(key, "HeapFree -> 1");
        return;
    }
    if (key == "coredll.dll!ORD#50") { // GetProcessHeap
        cpu.set_reg(0, 0x02000000u);
        log_once_or_summary(key, "GetProcessHeap -> 0x02000000");
        return;
    }
    if (key == "coredll.dll!ORD#33") { // LocalAlloc(flags, size)
        uint32_t flags = cpu.reg(0);
        uint32_t sz = cpu.reg(1);
        uint32_t ptr = bump_alloc(sz, (flags & 0x40u) != 0);
        cpu.set_reg(0, ptr);
        log_once_or_summary(key, "LocalAlloc(" + std::to_string(sz) + ") -> 0x" + std::to_string(ptr));
        return;
    }
    if (key == "coredll.dll!ORD#34") { // LocalReAlloc(hMem, uBytes, uFlags)
        uint32_t old_ptr = cpu.reg(0);
        uint32_t new_sz = cpu.reg(1);
        uint32_t new_ptr = bump_alloc(new_sz, (cpu.reg(2) & 0x40u) != 0);
        if (old_ptr && new_ptr) {
            uint32_t copy_sz = std::min(heap_sizes_[old_ptr], new_sz);
            for (uint32_t i = 0; i < copy_sz; ++i) cpu.write8(new_ptr + i, cpu.read8(old_ptr + i));
        }
        cpu.set_reg(0, new_ptr);
        log_once_or_summary(key, "LocalReAlloc(" + std::to_string(new_sz) + ") -> 0x" + std::to_string(new_ptr));
        return;
    }
    if (key == "coredll.dll!ORD#35") { // LocalSize
        auto it = heap_sizes_.find(cpu.reg(0));
        cpu.set_reg(0, (it != heap_sizes_.end()) ? it->second : 0u);
        log_once_or_summary(key, "LocalSize -> " + std::to_string(cpu.reg(0)));
        return;
    }
    if (key == "coredll.dll!ORD#36" || key == "coredll.dll!ORD#1018") { // LocalFree / free
        cpu.set_reg(0, 0);
        log_once_or_summary(key, std::string(key == "coredll.dll!ORD#36" ? "LocalFree" : "free"));
        return;
    }
    if (key == "coredll.dll!ORD#1041") { // malloc(size)
        uint32_t sz = cpu.reg(0);
        uint32_t ptr = bump_alloc(sz, true);
        cpu.set_reg(0, ptr);
        log_once_or_summary(key, "malloc(" + std::to_string(sz) + ") -> 0x" + std::to_string(ptr));
        return;
    }
    if (key == "coredll.dll!ORD#1047") { // memset(dst, val, n)
        uint32_t dst = cpu.reg(0);
        uint8_t val = static_cast<uint8_t>(cpu.reg(1) & 0xFFu);
        uint32_t n = std::min<uint32_t>(cpu.reg(2), 1024u * 1024u);
        for (uint32_t i = 0; i < n; ++i) cpu.write8(dst + i, val);
        cpu.set_reg(0, dst);
        log_once_or_summary(key, "memset(n=" + std::to_string(n) + ")");
        return;
    }
    if (key == "coredll.dll!ORD#1044" || key == "coredll.dll!ORD#1046") { // memcpy / memmove
        uint32_t dst = cpu.reg(0);
        uint32_t src = cpu.reg(1);
        uint32_t n = std::min<uint32_t>(cpu.reg(2), 1024u * 1024u);
        std::vector<uint8_t> tmp(n);
        for (uint32_t i = 0; i < n; ++i) tmp[i] = cpu.read8(src + i);
        for (uint32_t i = 0; i < n; ++i) cpu.write8(dst + i, tmp[i]);
        cpu.set_reg(0, dst);
        log_once_or_summary(key, "memcpy/move(n=" + std::to_string(n) + ")");
        return;
    }
    if (key == "coredll.dll!ORD#1043") { // memcmp
        uint32_t a = cpu.reg(0), b = cpu.reg(1), n = std::min<uint32_t>(cpu.reg(2), 65536u);
        int cmp = 0;
        for (uint32_t i = 0; i < n; ++i) {
            uint8_t ca = cpu.read8(a + i), cb = cpu.read8(b + i);
            if (ca != cb) { cmp = (ca < cb) ? -1 : 1; break; }
        }
        cpu.set_reg(0, static_cast<uint32_t>(cmp));
        log_once_or_summary(key, "memcmp -> " + std::to_string(cmp));
        return;
    }

    // --- Module / Window / Registry ---
    if (key == "coredll.dll!ORD#537") { // GetModuleFileNameW(hMod, lpFile, nSize)
        std::string path = "\\StorageCard\\iNavi.exe";
        uint32_t max_chars = cpu.reg(2);
        write_ascii_to_u16(cpu, cpu.reg(1), path, max_chars);
        uint32_t len = static_cast<uint32_t>(std::min<size_t>(path.size(), max_chars > 0 ? max_chars - 1 : 0));
        cpu.set_reg(0, len);
        log_once_or_summary(key, "GetModuleFileNameW -> " + path);
        return;
    }
    if (key == "coredll.dll!ORD#286") { // FindWindowW(lpClass, lpWindow)
        std::string cls, win;
        read_u16_str_to_ascii(cpu, cpu.reg(0), cls);
        read_u16_str_to_ascii(cpu, cpu.reg(1), win);
        cpu.set_reg(0, 0); // not already running
        log_once_or_summary(key, "FindWindowW(\"" + cls + "\", \"" + win + "\") -> NULL");
        return;
    }
    if (key == "coredll.dll!ORD#461") { // RegOpenKeyExW
        std::string sub;
        read_u16_str_to_ascii(cpu, cpu.reg(1), sub);
        cpu.set_reg(0, 2); // ERROR_FILE_NOT_FOUND
        log_once_or_summary(key, "RegOpenKeyExW(\"" + sub + "\") -> NOT_FOUND");
        return;
    }
    if (key == "coredll.dll!ORD#463") { // RegQueryValueExW
        cpu.set_reg(0, 2); // ERROR_FILE_NOT_FOUND
        log_once_or_summary(key, "RegQueryValueExW -> NOT_FOUND");
        return;
    }
    if (key == "coredll.dll!ORD#455") { // RegCloseKey
        cpu.set_reg(0, 0); // ERROR_SUCCESS
        log_once_or_summary(key, "RegCloseKey -> SUCCESS");
        return;
    }
    // --- Verified v0.8 File / Window / Message APIs ---
    if (key == "coredll.dll!ORD#3") { // DeleteCriticalSection
        cpu.set_reg(0, 1);
        log_once_or_summary(key, "DeleteCriticalSection");
        return;
    }
    if (key == "coredll.dll!ORD#168") { // CreateFileW
        std::string wpath;
        read_u16_str_to_ascii(cpu, cpu.reg(0), wpath);
        std::string mapped = map_wince_path(wpath);
        FILE* fp = std::fopen(mapped.c_str(), "rb");
        if (fp) {
            std::fclose(fp);
            cpu.set_reg(0, 0x30001001u); // found on disk
            log_once_or_summary(key, "CreateFileW(\"" + wpath + "\") -> OK");
        } else {
            last_error_ = 2; // ERROR_FILE_NOT_FOUND
            cpu.set_reg(0, 0xFFFFFFFFu); // INVALID_HANDLE_VALUE
            log_once_or_summary(key, "CreateFileW(\"" + wpath + "\") -> NOT_FOUND");
        }
        return;
    }
    if (key == "coredll.dll!ORD#95") { // RegisterClassW
        uint32_t wc = cpu.reg(0);
        uint32_t cls_ptr = wc ? cpu.read32(wc + 36) : 0; // WNDCLASSW.lpszClassName
        std::string cls;
        read_u16_str_to_ascii(cpu, cls_ptr, cls);
        static uint16_t atom = 0xC001u;
        cpu.set_reg(0, atom++);
        log_once_or_summary(key, "RegisterClassW(\"" + cls + "\") -> ATOM");
        return;
    }
    if (key == "coredll.dll!ORD#878") { // GetClassInfoW
        std::string cls;
        read_u16_str_to_ascii(cpu, cpu.reg(1), cls);
        cpu.set_reg(0, 0); // not registered yet -> prompts RegisterClassW
        log_once_or_summary(key, "GetClassInfoW(\"" + cls + "\") -> 0");
        return;
    }
    if (key == "coredll.dll!ORD#246") { // CreateWindowExW
        std::string cls, title;
        read_u16_str_to_ascii(cpu, cpu.reg(1), cls);
        read_u16_str_to_ascii(cpu, cpu.reg(2), title);
        cpu.set_reg(0, 0x40001001u); // valid HWND
        log_once_or_summary(key, "CreateWindowExW(\"" + cls + "\", \"" + title + "\") -> HWND 0x40001001");
        return;
    }
    if (key == "coredll.dll!ORD#264") { // DefWindowProcW
        cpu.set_reg(0, 0);
        log_once_or_summary(key, "DefWindowProcW");
        return;
    }
    if (key == "coredll.dll!ORD#160") { // CreateDirectoryW
        std::string dir;
        read_u16_str_to_ascii(cpu, cpu.reg(0), dir);
        cpu.set_reg(0, 1);
        log_once_or_summary(key, "CreateDirectoryW(\"" + dir + "\") -> OK");
        return;
    }
    if (key == "coredll.dll!ORD#167") { // FindFirstFileW
        std::string pat;
        read_u16_str_to_ascii(cpu, cpu.reg(0), pat);
        last_error_ = 2; // ERROR_FILE_NOT_FOUND
        cpu.set_reg(0, 0xFFFFFFFFu); // INVALID_HANDLE_VALUE
        log_once_or_summary(key, "FindFirstFileW(\"" + pat + "\") -> NOT_FOUND");
        return;
    }
    if (key == "coredll.dll!ORD#180") { // FindClose
        cpu.set_reg(0, 1);
        log_once_or_summary(key, "FindClose -> 1");
        return;
    }
    if (key == "coredll.dll!ORD#266") { // ShowWindow
        cpu.set_reg(0, 1);
        log_once_or_summary(key, "ShowWindow(hwnd=0x" + std::to_string(cpu.reg(0)) + ", cmd=" + std::to_string(cpu.reg(1)) + ")");
        return;
    }
    if (key == "coredll.dll!ORD#728") { // LoadIconW
        cpu.set_reg(0, 0x20001001u);
        log_once_or_summary(key, "LoadIconW -> 0x20001001");
        return;
    }
    if (key == "coredll.dll!ORD#859") { // DispatchMessageW
        cpu.set_reg(0, 0);
        log_once_or_summary(key, "DispatchMessageW");
        return;
    }
    if (key == "coredll.dll!ORD#861") { // GetMessageW
        cpu.set_reg(0, 0);
        log_once_or_summary(key, "GetMessageW -> 0 (queue empty)");
        return;
    }
    if (key == "coredll.dll!ORD#864") { // PeekMessageW
        cpu.set_reg(0, 0);
        log_once_or_summary(key, "PeekMessageW -> 0 (no msg)");
        return;
    }
    if (key == "winsock.dll!WSAStartup") {
        cpu.set_reg(0, 0); // success
        log_once_or_summary(key, "WSAStartup -> 0 (OK)");
        return;
    }

    cpu.set_reg(0, 0);
    log_once_or_summary(key, "TRAP: " + key + " -> R0=0 (stub)");
}

}  // namespace wince
