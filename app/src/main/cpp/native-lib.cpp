#include <android/bitmap.h>
#include <jni.h>

#include <cstring>
#include <memory>
#include <sstream>
#include <vector>

#include "arm_cpu.h"
#include "hle_runtime.h"
#include "pe_loader.h"
#include "unicorn_backend.h"

namespace {
std::unique_ptr<wince::ArmCpu> g_cpu;
std::unique_ptr<wince::HleRuntime> g_hle;
std::unique_ptr<wince::MultiModuleLoader> g_loader;
std::unique_ptr<wince::UnicornBackend> g_unicorn;
uint32_t g_next_dll_base = 0x00900000u;
}  // namespace

extern "C" JNIEXPORT jboolean JNICALL
Java_com_winceemu_MainActivity_nativeInit(JNIEnv* env, jobject, jint width, jint height, jstring jStorageRoot) {
    g_cpu = std::make_unique<wince::ArmCpu>();
    g_hle = std::make_unique<wince::HleRuntime>(width, height);
    g_loader = std::make_unique<wince::MultiModuleLoader>();
    g_unicorn = std::make_unique<wince::UnicornBackend>();
    g_next_dll_base = 0x00900000u;

    if (jStorageRoot) {
        const char* s = env->GetStringUTFChars(jStorageRoot, nullptr);
        if (s) g_hle->set_storage_root(s);
        env->ReleaseStringUTFChars(jStorageRoot, s);
    }

    g_cpu->map_region(0x01000000u, 0x00200000u); // 2 MB stack
    g_cpu->map_region(0x02000000u, 0x04000000u); // 64 MB heap
    g_hle->install_trampolines(*g_cpu);
    g_cpu->set_swi_handler([](uint32_t imm24, wince::ArmCpu& cpu) {
        if (g_hle) g_hle->dispatch_swi(imm24, cpu);
    });
    g_unicorn->init(*g_hle);
    return JNI_TRUE;
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_winceemu_MainActivity_nativeLoadModule(JNIEnv* env, jobject, jstring jname, jbyteArray data, jboolean isMainExe) {
    if (!g_cpu || !g_loader || !g_hle) return env->NewStringUTF("엔진 미초기화");
    const char* cname = env->GetStringUTFChars(jname, nullptr);
    std::string name(cname ? cname : "module");
    env->ReleaseStringUTFChars(jname, cname);

    const jsize len = env->GetArrayLength(data);
    std::vector<uint8_t> buf(static_cast<size_t>(len));
    env->GetByteArrayRegion(data, 0, len, reinterpret_cast<jbyte*>(buf.data()));

    uint32_t force_base = isMainExe ? 0x00010000u : g_next_dll_base;
    if (!isMainExe) g_next_dll_base += 0x00200000u;

    auto mod = g_loader->load_pe32(name, buf.data(), buf.size(), force_base, *g_cpu, *g_hle);
    if (!mod.valid) {
        return env->NewStringUTF(("로드 실패: " + mod.error).c_str());
    }
    g_loader->bind_imports(mod, buf.data(), buf.size(), *g_cpu, *g_hle);
    if (isMainExe) {
        g_cpu->reset(mod.loaded_base + mod.entry_rva, 0x011FF000u);
    }

    std::ostringstream oss;
    oss << name << " 로드됨 | base=0x" << std::hex << mod.loaded_base
        << " reloc=" << std::dec << mod.relocations_applied
        << " dllBind=" << mod.imports_bound_dll
        << " hleBind=" << mod.imports_bound_hle;
    return env->NewStringUTF(oss.str().c_str());
}

extern "C" JNIEXPORT jint JNICALL
Java_com_winceemu_MainActivity_nativeRunSteps(JNIEnv*, jobject, jint maxSteps) {
    if (!g_cpu) return 0;
    return g_cpu->run_steps(maxSteps);
}

extern "C" JNIEXPORT void JNICALL
Java_com_winceemu_MainActivity_nativeRenderFramebuffer(JNIEnv* env, jobject, jobject bitmap) {
    if (!g_hle) return;
    AndroidBitmapInfo info;
    void* pixels = nullptr;
    if (AndroidBitmap_getInfo(env, bitmap, &info) < 0) return;
    if (AndroidBitmap_lockPixels(env, bitmap, &pixels) < 0) return;
    const auto& fb = g_hle->framebuffer();
    std::memcpy(pixels, fb.data(), std::min<size_t>(fb.size() * 4, info.stride * info.height));
    AndroidBitmap_unlockPixels(env, bitmap);
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_winceemu_MainActivity_nativeGetStatus(JNIEnv* env, jobject) {
    if (!g_cpu || !g_hle) return env->NewStringUTF("미초기화");
    std::ostringstream oss;
    oss << "[ARMv4T-v0.7] PC=0x" << std::hex << g_cpu->reg(15)
        << " SP=0x" << g_cpu->reg(13)
        << " executed=" << std::dec << g_cpu->executed()
        << " | " << g_hle->last_log() << "\n";
    const auto& logs = g_hle->logs();
    const size_t start = logs.size() > 60 ? logs.size() - 60 : 0;
    for (size_t i = start; i < logs.size(); ++i) {
        oss << "  " << logs[i] << "\n";
    }
    return env->NewStringUTF(oss.str().c_str());
}
