#include <dlfcn.h>
#include <fstream>
#include <string>
#include <pl/Mod.hpp>
#include <pl/memory/Hook.hpp>

namespace {

constexpr const char* kGlyphUtf8       = "\xEE\xA4\x80";
constexpr const char* kLunarPrefix     = "\xC2\xA7" "f\xEE\xA4\x80\xC2\xA7" "r ";
constexpr const char* kLocalPlayerName = "NxIoxq";

using GetNameTagFn = const std::string& (*)(void*);
GetNameTagFn gOrigActorNameTag       = nullptr;
GetNameTagFn gOrigActorFormattedTag  = nullptr;
GetNameTagFn gOrigPlayerFormattedTag = nullptr;

thread_local std::string gDecoratedTag;

void LogLine(const std::string& msg) {
    std::ofstream out("/sdcard/Download/lunar_nametag_log.txt", std::ios::app);
    if (out) out << msg << '\n';
}

const std::string& Decorate(const std::string& raw) {
    if (raw.find(kLocalPlayerName) != std::string::npos &&
        raw.find(kGlyphUtf8) == std::string::npos) {
        gDecoratedTag = std::string(kLunarPrefix) + raw;
        return gDecoratedTag;
    }
    return raw;
}

const std::string& HookActorNameTag(void* self) {
    return Decorate(gOrigActorNameTag(self));
}

const std::string& HookActorFormattedTag(void* self) {
    return Decorate(gOrigActorFormattedTag(self));
}

const std::string& HookPlayerFormattedTag(void* self) {
    return Decorate(gOrigPlayerFormattedTag(self));
}

bool TryHook(void* lib, const char* sym, void* detour, void** orig) {
    void* target = dlsym(lib, sym);
    LogLine(std::string(sym) + " -> " + (target ? "FOUND" : "NULL"));
    if (!target) return false;
    pl::memory::hook(target, detour, orig);
    return true;
}

} // namespace

class LunarNametagIconMod {
public:
    static LunarNametagIconMod& instance() {
        static LunarNametagIconMod inst;
        return inst;
    }

    LunarNametagIconMod() : mSelf(*ll::mod::NativeMod::current()) {}

    [[nodiscard]] ll::mod::NativeMod& getSelf() const { return mSelf; }

    bool load() { return true; }

    bool enable() {
        LogLine("=== LunarNametagIcon enable() ===");
        void* mc = dlopen("libminecraftpe.so", RTLD_NOLOAD);
        if (!mc) mc = dlopen("libminecraftpe.so", RTLD_LAZY);
        if (!mc) {
            LogLine("dlopen(libminecraftpe.so) -> NULL");
            return true;
        }

        TryHook(
            mc,
            "_ZNK5Actor10getNameTagEv",
            reinterpret_cast<void*>(&HookActorNameTag),
            reinterpret_cast<void**>(&gOrigActorNameTag)
        );
        TryHook(
            mc,
            "_ZNK5Actor19getFormattedNameTagEv",
            reinterpret_cast<void*>(&HookActorFormattedTag),
            reinterpret_cast<void**>(&gOrigActorFormattedTag)
        );
        TryHook(
            mc,
            "_ZNK6Player19getFormattedNameTagEv",
            reinterpret_cast<void*>(&HookPlayerFormattedTag),
            reinterpret_cast<void**>(&gOrigPlayerFormattedTag)
        );
        return true;
    }

    bool disable() { return true; }
    bool unload() { return true; }

private:
    ll::mod::NativeMod& mSelf;
};

PL_REGISTER_MOD(LunarNametagIconMod, LunarNametagIconMod::instance())
