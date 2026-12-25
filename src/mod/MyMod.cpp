#include <charconv>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <link.h>
#include <string>
#include <string_view>
#include <vector>
#include <pl/Mod.hpp>
#include <pl/memory/Hook.hpp>

namespace {

// U+E900 (Lunar badge) + U+200A (hair space matching the tight gap before "Urmatchable")
constexpr const char* kLunarPrefix = "\xEE\xA4\x80\xE2\x80\x8A";
constexpr const char* kLocalPlayerName = "NxIoxq";
constexpr const char* kLogPath = "/sdcard/Download/lunar_nametag_log.txt";

// Exact pattern from BedrockTools Signatures.cpp (SignatureId::ActorGetNameTag)
// Note: F3 03 08 AA = mov x19, x8 -> returns std::string by value (ARM64 sret)
constexpr std::string_view kActorGetNameTagSig =
    "? ? ? D1 ? ? ? A9 ? ? ? F9 ? ? ? A9 ? ? ? 91 "
    "55 D0 3B D5 F3 03 08 AA F4 03 00 AA ? ? ? F9 "
    "? ? ? F8 E8 03 00 91 ? ? ? ? E0 03 00 91 ? ? ? ?";

struct PatternByte {
    std::uint8_t value = 0;
    bool wildcard = true;
};

std::vector<PatternByte> parsePattern(std::string_view sig) {
    std::vector<PatternByte> out;
    while (!sig.empty()) {
        const auto space = sig.find(' ');
        const auto token = sig.substr(0, space);
        if (token == "?") {
            out.push_back({0, true});
        } else {
            unsigned val = 0;
            const auto res = std::from_chars(token.data(), token.data() + token.size(), val, 16);
            if (res.ec != std::errc{} || res.ptr != token.data() + token.size() || val > 0xff) {
                return {};
            }
            out.push_back({static_cast<std::uint8_t>(val), false});
        }
        if (space == std::string_view::npos) break;
        sig.remove_prefix(space + 1);
    }
    return out;
}

struct ScanCtx {
    std::vector<PatternByte> pattern;
    std::uintptr_t baseAddr = 0;
    std::uintptr_t match = 0;
    std::size_t hits = 0;
};

int scanCallback(dl_phdr_info* info, std::size_t, void* data) {
    auto& ctx = *static_cast<ScanCtx*>(data);
    const std::string_view path = info->dlpi_name ? info->dlpi_name : "";
    const auto slash = path.find_last_of('/');
    const auto file = (slash == std::string_view::npos) ? path : path.substr(slash + 1);
    if (file != "libminecraftpe.so") return 0;

    ctx.baseAddr = static_cast<std::uintptr_t>(info->dlpi_addr);

    for (ElfW(Half) i = 0; i < info->dlpi_phnum; ++i) {
        const auto& phdr = info->dlpi_phdr[i];
        if (phdr.p_type != PT_LOAD || (phdr.p_flags & (PF_X | PF_R)) != (PF_X | PF_R)) {
            continue;
        }
        const auto* base = reinterpret_cast<const std::uint8_t*>(info->dlpi_addr + phdr.p_vaddr);
        const std::size_t segSize = phdr.p_filesz;
        const std::size_t patSize = ctx.pattern.size();
        if (patSize == 0 || patSize > segSize) continue;

        for (std::size_t off = 0; off + patSize <= segSize; off += 4) {
            bool ok = true;
            for (std::size_t j = 0; j < patSize; ++j) {
                if (!ctx.pattern[j].wildcard && base[off + j] != ctx.pattern[j].value) {
                    ok = false;
                    break;
                }
            }
            if (ok) {
                ctx.match = reinterpret_cast<std::uintptr_t>(base + off);
                ++ctx.hits;
            }
        }
    }
    return 1;
}

using GetNameTagFn = std::string (*)(void*);
GetNameTagFn gOrigGetNameTag = nullptr;
int gLoggedSamples = 0;

std::string HookedGetNameTag(void* self) {
    std::string raw = gOrigGetNameTag(self);
    if (gLoggedSamples < 10 && !raw.empty()) {
        ++gLoggedSamples;
        std::ofstream log(kLogPath, std::ios::app);
        log << "sample[" << gLoggedSamples << "]: " << raw << "\n";
    }
    if (raw.find(kLocalPlayerName) != std::string::npos &&
        raw.find("\xEE\xA4\x80") == std::string::npos) {
        return std::string(kLunarPrefix) + raw;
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
        ScanCtx ctx{parsePattern(kActorGetNameTagSig)};
        dl_iterate_phdr(scanCallback, &ctx);

        std::ofstream log(kLogPath, std::ios::trunc);
        log << "=== LunarNametagIcon enable() ===\n";
        log << "base=0x" << std::hex << ctx.baseAddr
            << " pattern_bytes=" << std::dec << ctx.pattern.size()
            << " hits=" << ctx.hits
            << " addr=0x" << std::hex << ctx.match << std::dec << "\n";

        if (ctx.hits == 1 && ctx.match != 0) {
            pl::memory::hook(
                reinterpret_cast<void*>(ctx.match),
                reinterpret_cast<void*>(&HookedGetNameTag),
                reinterpret_cast<void**>(&gOrigGetNameTag)
            );
            log << "hook=INSTALLED\n";
        } else {
            log << "hook=SKIPPED (expected hits == 1)\n";
        }
        return true;
    }

    bool disable() { return true; }
    bool unload() { return true; }

private:
    ll::mod::NativeMod& mSelf;
};

PL_REGISTER_MOD(LunarNametagIconMod, LunarNametagIconMod::instance())
