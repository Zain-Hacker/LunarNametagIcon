#include <dlfcn.h>
#include <string>
#include <pl/Mod.hpp>
#include <pl/memory/Hook.hpp>

namespace {

constexpr const char* kLunarPrefix = "\xEE\xA4\x80 ";
constexpr const char* kLocalPlayerName = "NxIoxq";

using GetNameTagFn = const std::string& (*)(void*);
GetNameTagFn gOrigGetNameTag = nullptr;
thread_local std::string gDecoratedTag;

const std::string& HookedGetNameTag(void* self) {
    const std::string& raw = gOrigGetNameTag(self);
    if (raw.find(kLocalPlayerName) != std::string::npos &&
        raw.find(kLunarPrefix) == std::string::npos) {
        gDecoratedTag = std::string(kLunarPrefix) + raw;
        return gDecoratedTag;
    }
    return raw;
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
        void* mc = dlopen("libminecraftpe.so", RTLD_NOLOAD);
        if (!mc) mc = dlopen("libminecraftpe.so", RTLD_LAZY);
        if (!mc) return true;

        void* target = dlsym(mc, "_ZNK5Actor10getNameTagEv");
        if (target) {
            pl::memory::hook(
                target,
                reinterpret_cast<void*>(&HookedGetNameTag),
                reinterpret_cast<void**>(&gOrigGetNameTag),
                pl::memory::Priority::Normal
            );
        }
        return true;
    }

    bool disable() { return true; }
    bool unload() { return true; }

private:
    ll::mod::NativeMod& mSelf;
};

PL_REGISTER_MOD(LunarNametagIconMod, LunarNametagIconMod::instance())
