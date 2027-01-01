#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "arm_cpu.h"

namespace wince {

constexpr uint32_t kTrampolineBase = 0x70000000u;
constexpr uint32_t kTrampolineSize = 0x00010000u;
constexpr uint32_t kTrampolineStride = 8u;

class HleRuntime {
public:
    HleRuntime(int width = 480, int height = 272);

    void set_storage_root(const std::string& android_root);
    std::string map_wince_path(const std::string& wince_path) const;

    void install_trampolines(ArmCpu& cpu);
    uint32_t lookup_trampoline(const std::string& dll, bool by_ordinal, uint16_t ord, const std::string& name) const;
    void dispatch_swi(uint32_t imm24, ArmCpu& cpu);

    void fill_rect(int x, int y, int w, int h, uint32_t argb);
    const std::vector<uint32_t>& framebuffer() const { return fb_; }
    const std::vector<std::string>& logs() const { return logs_; }
    const std::map<std::string, uint64_t>& call_counts() const { return call_counts_; }
    std::string last_log() const { return logs_.empty() ? "초기화됨" : logs_.back(); }

private:
    void log_once_or_summary(const std::string& key, const std::string& detail);

    int width_;
    int height_;
    std::string storage_root_ = "/data/data/com.winceemu/files/SE";
    uint32_t next_heap_ = 0x02000000u;
    uint32_t heap_limit_ = 0x06000000u;
    uint32_t next_tls_ = 1u;
    uint32_t last_error_ = 0u;
    std::map<uint32_t, uint32_t> tls_slots_;
    std::map<uint32_t, uint32_t> heap_sizes_;
    std::map<std::string, uint64_t> call_counts_;
    std::vector<uint32_t> fb_;
    std::vector<std::string> logs_;
};

}  // namespace wince
