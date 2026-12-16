// Zygisk module: patch ColorOS libbluetooth_jni.so in com.android.bluetooth so that
// non-OPPO LE Audio earbuds keep their LE Audio UUIDs and VCP volume changes never stall.
//
// The library is patched in memory right after it is dlopen()ed (before JNI_OnLoad runs).
// Patch sites are located by log strings and instruction shapes, not fixed offsets; if any
// signature does not match, that patch is skipped and the library is left untouched there.
#include <android/dlext.h>
#include <android/log.h>
#include <dlfcn.h>
#include <elf.h>
#include <errno.h>
#include <link.h>
#include <pthread.h>
#include <sys/mman.h>
#include <sys/sysmacros.h>
#include <unistd.h>

#include <atomic>
#include <cstdio>
#include <cstring>

#include "patcher.h"
#include "zygisk.hpp"

#define LOG_TAG "OplusLeaUnlock"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define LOGW(...) __android_log_print(ANDROID_LOG_WARN, LOG_TAG, __VA_ARGS__)

namespace {

constexpr const char* kTargetProcess = "com.android.bluetooth";
constexpr const char* kTargetLib = "libbluetooth_jni.so";
constexpr const char* kLoaderLib = "libnativeloader.so";

using DlopenExtFn = void* (*)(const char*, int, const android_dlextinfo*);
using DlopenFn = void* (*)(const char*, int);
DlopenExtFn g_orig_dlopen_ext = nullptr;
DlopenFn g_orig_dlopen = nullptr;

std::atomic<bool> g_patched{false};
pthread_mutex_t g_patch_lock = PTHREAD_MUTEX_INITIALIZER;
char g_hook_info[256] = "hook=not-installed";

const char* BaseName(const char* path) {
    const char* slash = strrchr(path, '/');
    return slash != nullptr ? slash + 1 : path;
}

struct LibInfo {
    uintptr_t base = 0;
    lea::Image image;
    bool found = false;
};

int FindLib(dl_phdr_info* info, size_t, void* data) {
    auto* lib = static_cast<LibInfo*>(data);
    if (info->dlpi_name == nullptr || strcmp(BaseName(info->dlpi_name), kTargetLib) != 0) return 0;
    lib->base = info->dlpi_addr;
    lib->image.base = reinterpret_cast<const uint8_t*>(info->dlpi_addr);
    for (int i = 0; i < info->dlpi_phnum; ++i) {
        const ElfW(Phdr)& ph = info->dlpi_phdr[i];
        if (ph.p_type != PT_LOAD) continue;
        lib->image.segments.push_back({ph.p_vaddr, ph.p_filesz, (ph.p_flags & PF_X) != 0});
    }
    lib->found = true;
    return 1;
}

bool WriteCode(uintptr_t addr, const lea::Patch& patch) {
    const size_t len = patch.replace.size() * sizeof(uint32_t);
    if (memcmp(reinterpret_cast<const void*>(addr), patch.expect.data(), len) != 0) {
        LOGW("%s: code changed since scan, skipped", patch.name.c_str());
        return false;
    }
    const uintptr_t page_size = static_cast<uintptr_t>(sysconf(_SC_PAGESIZE));
    const uintptr_t start = addr & ~(page_size - 1);
    const uintptr_t end = (addr + len + page_size - 1) & ~(page_size - 1);
    // Keep code pages executable throughout; the library has not run any code yet.
    const int original = patch.code ? PROT_READ | PROT_EXEC : PROT_READ;
    if (mprotect(reinterpret_cast<void*>(start), end - start, original | PROT_WRITE) != 0) {
        LOGW("%s: mprotect writable failed: %s", patch.name.c_str(), strerror(errno));
        return false;
    }
    memcpy(reinterpret_cast<void*>(addr), patch.replace.data(), len);
    if (patch.code) {
        __builtin___clear_cache(reinterpret_cast<char*>(addr), reinterpret_cast<char*>(addr + len));
    }
    if (mprotect(reinterpret_cast<void*>(start), end - start, original) != 0) {
        LOGW("%s: restoring protection failed: %s", patch.name.c_str(), strerror(errno));
    }
    return memcmp(reinterpret_cast<const void*>(addr), patch.replace.data(), len) == 0;
}

// Readable by the boot script; the Bluetooth uid owns /data/misc/bluetooth.
constexpr const char* kStatusFile = "/data/misc/bluetooth/zygisk-oplus-leaudio.status";

void PatchLoadedLibrary(const char* reason) {
    if (g_patched.load()) return;
    pthread_mutex_lock(&g_patch_lock);
    if (!g_patched.load()) {
        LibInfo lib;
        dl_iterate_phdr(FindLib, &lib);
        if (lib.found) {
            g_patched.store(true);
            FILE* status = fopen(kStatusFile, "we");
            if (status != nullptr) fprintf(status, "pid=%d\n", getpid());
            int applied = 0;
            for (const lea::Patch& p : lea::FindAllPatches(lib.image)) {
                const char* result = "skipped";
                switch (p.state) {
                    case lea::State::Found:
                        if (WriteCode(lib.base + p.vaddr, p)) {
                            ++applied;
                            result = "applied";
                            LOGI("%s: applied at +0x%llx (%s)", p.name.c_str(),
                                 static_cast<unsigned long long>(p.vaddr), p.detail.c_str());
                        } else {
                            result = "write-failed";
                        }
                        break;
                    case lea::State::AlreadyPatched:
                        result = "already";
                        LOGI("%s: already patched at +0x%llx", p.name.c_str(),
                             static_cast<unsigned long long>(p.vaddr));
                        break;
                    case lea::State::NotFound:
                        result = "not-found";
                        LOGW("%s: signature not found, skipped (%s)", p.name.c_str(), p.detail.c_str());
                        break;
                }
                if (status != nullptr) {
                    fprintf(status, "%s=%s +0x%llx %s\n", p.name.c_str(), result,
                            static_cast<unsigned long long>(p.vaddr), p.detail.c_str());
                }
            }
            LOGI("pid %d: %d patch(es) applied (%s)", getpid(), applied, reason);
            if (status != nullptr) {
                fprintf(status, "applied=%d via=%s\n%s\n", applied, reason, g_hook_info);
                fclose(status);
            }
        }
    }
    pthread_mutex_unlock(&g_patch_lock);
}

void MaybePatch(void* handle, const char* filename) {
    if (handle != nullptr && filename != nullptr && !g_patched.load() &&
        strcmp(BaseName(filename), kTargetLib) == 0) {
        PatchLoadedLibrary("dlopen hook");
    }
}

void* HookedDlopenExt(const char* filename, int flags, const android_dlextinfo* info) {
    void* handle = g_orig_dlopen_ext(filename, flags, info);
    MaybePatch(handle, filename);
    return handle;
}

void* HookedDlopen(const char* filename, int flags) {
    void* handle = g_orig_dlopen(filename, flags);
    MaybePatch(handle, filename);
    return handle;
}

bool FindMapping(const char* name, dev_t* dev, ino_t* inode) {
    FILE* maps = fopen("/proc/self/maps", "re");
    if (maps == nullptr) return false;
    char line[512];
    bool found = false;
    while (fgets(line, sizeof(line), maps) != nullptr) {
        unsigned int dev_major, dev_minor;
        unsigned long ino;
        char path[256] = {};
        if (sscanf(line, "%*lx-%*lx %*4s %*lx %x:%x %lu %255s", &dev_major, &dev_minor, &ino, path) != 4) {
            continue;
        }
        if (strcmp(BaseName(path), name) != 0) continue;
        *dev = makedev(dev_major, dev_minor);
        *inode = static_cast<ino_t>(ino);
        found = true;
        break;
    }
    fclose(maps);
    return found;
}

void* PollThread(void*) {
    // Fallback when the PLT hook is unavailable: poll for the library briefly.
    for (int i = 0; i < 30000 && !g_patched.load(); ++i) {
        PatchLoadedLibrary("poll");
        usleep(2000);
    }
    return nullptr;
}

void InstallHooks(zygisk::Api* api) {
    dev_t dev = 0;
    ino_t inode = 0;
    bool hooked = false;
    bool mapped = FindMapping(kLoaderLib, &dev, &inode);
    bool committed = false;
    if (mapped) {
        api->pltHookRegister(dev, inode, "android_dlopen_ext",
                             reinterpret_cast<void*>(HookedDlopenExt),
                             reinterpret_cast<void**>(&g_orig_dlopen_ext));
        api->pltHookRegister(dev, inode, "dlopen", reinterpret_cast<void*>(HookedDlopen),
                             reinterpret_cast<void**>(&g_orig_dlopen));
        committed = api->pltHookCommit();
        hooked = g_orig_dlopen_ext != nullptr || g_orig_dlopen != nullptr;
    }
    snprintf(g_hook_info, sizeof(g_hook_info),
             "hook=%s mapped=%d dev=%u:%u inode=%lu commit=%d dlopen_ext=%d dlopen=%d",
             hooked ? "installed" : "unavailable", mapped, major(dev), minor(dev),
             static_cast<unsigned long>(inode), committed, g_orig_dlopen_ext != nullptr,
             g_orig_dlopen != nullptr);
    LOGI("pid %d: %s", getpid(), g_hook_info);
    // The library may already be loaded (e.g. preloaded); patch it right away if so.
    PatchLoadedLibrary("already loaded");
    if (!hooked && !g_patched.load()) {
        pthread_t thread;
        if (pthread_create(&thread, nullptr, PollThread, nullptr) == 0) pthread_detach(thread);
    }
}

class OplusLeaUnlock : public zygisk::ModuleBase {
public:
    void onLoad(zygisk::Api* api, JNIEnv* env) override {
        api_ = api;
        env_ = env;
    }

    void preAppSpecialize(zygisk::AppSpecializeArgs* args) override {
        target_ = false;
        if (args->nice_name != nullptr) {
            const char* name = env_->GetStringUTFChars(args->nice_name, nullptr);
            if (name != nullptr) {
                target_ = strcmp(name, kTargetProcess) == 0;
                env_->ReleaseStringUTFChars(args->nice_name, name);
            }
        }
        if (!target_) api_->setOption(zygisk::Option::DLCLOSE_MODULE_LIBRARY);
    }

    void postAppSpecialize(const zygisk::AppSpecializeArgs*) override {
        if (target_) InstallHooks(api_);
    }

    void preServerSpecialize(zygisk::ServerSpecializeArgs*) override {
        api_->setOption(zygisk::Option::DLCLOSE_MODULE_LIBRARY);
    }

private:
    zygisk::Api* api_ = nullptr;
    JNIEnv* env_ = nullptr;
    bool target_ = false;
};

}  // namespace

REGISTER_ZYGISK_MODULE(OplusLeaUnlock)
