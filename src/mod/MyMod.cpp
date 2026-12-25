#include <GLES2/gl2.h>
#include <charconv>
#include <cstdint>
#include <cstring>
#include <dlfcn.h>
#include <fstream>
#include <link.h>
#include <string>
#include <string_view>
#include <vector>
#include <pl/Mod.hpp>
#include <pl/memory/Hook.hpp>

namespace {

constexpr const char* kNamePad = "  ";
constexpr const char* kLocalPlayerName = "NxIoxq";
constexpr const char* kRgbaPath = "/sdcard/Download/lunar_icon.rgba";
constexpr const char* kLogPath = "/sdcard/Download/lunar_nametag_log.txt";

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
    std::uintptr_t match = 0;
    std::size_t hits = 0;
};

int scanCallback(dl_phdr_info* info, std::size_t, void* data) {
    auto& ctx = *static_cast<ScanCtx*>(data);
    const std::string_view path = info->dlpi_name ? info->dlpi_name : "";
    const auto slash = path.find_last_of('/');
    const auto file = (slash == std::string_view::npos) ? path : path.substr(slash + 1);
    if (file != "libminecraftpe.so") return 0;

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

using EglSwapFn = unsigned int (*)(void*, void*);
EglSwapFn gOrigSwap = nullptr;

GLuint gTex = 0;
GLuint gProg = 0;
bool gTexTried = false;

GLuint compileShader(GLenum type, const char* src) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    return s;
}

void ensureGlAssets() {
    if (gTexTried) return;
    gTexTried = true;

    std::ifstream in(kRgbaPath, std::ios::binary);
    if (!in) return;
    std::uint32_t w = 0, h = 0;
    in.read(reinterpret_cast<char*>(&w), 4);
    in.read(reinterpret_cast<char*>(&h), 4);
    if (w == 0 || h == 0 || w > 4096 || h > 4096) return;

    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(w) * h * 4);
    in.read(reinterpret_cast<char*>(pixels.data()), static_cast<std::streamsize>(pixels.size()));
    if (!in) return;

    glGenTextures(1, &gTex);
    glBindTexture(GL_TEXTURE_2D, gTex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, static_cast<GLsizei>(w), static_cast<GLsizei>(h),
                 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    glGenerateMipmap(GL_TEXTURE_2D);

    static constexpr const char* kVert =
        "attribute vec2 aPos; attribute vec2 aUv; varying vec2 vUv;"
        "void main(){ vUv = aUv; gl_Position = vec4(aPos, 0.0, 1.0); }";
    static constexpr const char* kFrag =
        "precision mediump float; varying vec2 vUv; uniform sampler2D uTex;"
        "void main(){ gl_FragColor = texture2D(uTex, vUv); }";
    gProg = glCreateProgram();
    glAttachShader(gProg, compileShader(GL_VERTEX_SHADER, kVert));
    glAttachShader(gProg, compileShader(GL_FRAGMENT_SHADER, kFrag));
    glLinkProgram(gProg);
}

unsigned int HookedEglSwap(void* dpy, void* surf) {
    ensureGlAssets();
    if (gTex != 0 && gProg != 0) {
        GLint vp[4] = {0, 0, 0, 0};
        glGetIntegerv(GL_VIEWPORT, vp);
        if (vp[2] > 0 && vp[3] > 0) {
            // 7px logical height scaled by screen density, anchored left of third-person center tag
            const float px = static_cast<float>(vp[3]) * (7.0f / 270.0f);
            const float cx = static_cast<float>(vp[2]) * 0.5f - px * 2.65f;
            const float cy = static_cast<float>(vp[3]) * 0.5f + px * 2.25f;
            const float x0 = (cx / vp[2]) * 2.0f - 1.0f;
            const float x1 = ((cx + px) / vp[2]) * 2.0f - 1.0f;
            const float y0 = 1.0f - ((cy + px) / vp[3]) * 2.0f;
            const float y1 = 1.0f - (cy / vp[3]) * 2.0f;
            const float verts[] = {
                x0, y0, 0.0f, 1.0f,
                x1, y0, 1.0f, 1.0f,
                x0, y1, 0.0f, 0.0f,
                x1, y1, 1.0f, 0.0f,
            };
            GLint prevProg = 0, prevTex = 0;
            GLboolean prevBlend = glIsEnabled(GL_BLEND);
            GLboolean prevDepth = glIsEnabled(GL_DEPTH_TEST);
            glGetIntegerv(GL_CURRENT_PROGRAM, &prevProg);
            glGetIntegerv(GL_TEXTURE_BINDING_2D, &prevTex);

            glDisable(GL_DEPTH_TEST);
            glEnable(GL_BLEND);
            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            glUseProgram(gProg);
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D, gTex);
            const GLint locPos = glGetAttribLocation(gProg, "aPos");
            const GLint locUv = glGetAttribLocation(gProg, "aUv");
            glBindBuffer(GL_ARRAY_BUFFER, 0);
            glEnableVertexAttribArray(locPos);
            glEnableVertexAttribArray(locUv);
            glVertexAttribPointer(locPos, 2, GL_FLOAT, GL_FALSE, 16, verts);
            glVertexAttribPointer(locUv, 2, GL_FLOAT, GL_FALSE, 16, verts + 2);
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
            glDisableVertexAttribArray(locPos);
            glDisableVertexAttribArray(locUv);

            glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(prevTex));
            glUseProgram(static_cast<GLuint>(prevProg));
            if (!prevBlend) glDisable(GL_BLEND);
            if (prevDepth) glEnable(GL_DEPTH_TEST);
        }
    }
    return gOrigSwap(dpy, surf);
}

std::string HookedGetNameTag(void* self) {
    std::string raw = gOrigGetNameTag(self);
    if (raw.find(kLocalPlayerName) != std::string::npos &&
        raw.rfind(kNamePad, 0) != 0) {
        return std::string(kNamePad) + raw;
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
        log << "hits=" << ctx.hits << " addr=0x" << std::hex << ctx.match << std::dec << "\n";

        if (ctx.hits == 1 && ctx.match != 0) {
            pl::memory::hook(
                reinterpret_cast<void*>(ctx.match),
                reinterpret_cast<void*>(&HookedGetNameTag),
                reinterpret_cast<void**>(&gOrigGetNameTag)
            );
        }
        if (void* egl = dlopen("libEGL.so", RTLD_LAZY)) {
            if (void* swapSym = dlsym(egl, "eglSwapBuffers")) {
                pl::memory::hook(
                    swapSym,
                    reinterpret_cast<void*>(&HookedEglSwap),
                    reinterpret_cast<void**>(&gOrigSwap)
                );
                log << "eglSwapBuffers=HOOKED\n";
            }
        }
        return true;
    }

    bool disable() { return true; }
    bool unload() { return true; }

private:
    ll::mod::NativeMod& mSelf;
};

PL_REGISTER_MOD(LunarNametagIconMod, LunarNametagIconMod::instance())
