#include <GLES2/gl2.h>
#include <charconv>
#include <cstdint>
#include <cstring>
#include <dlfcn.h>
#include <fstream>
#include <link.h>
#include <string>
#include <string_view>
#include <type_traits>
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

struct GlApi {
    GLuint (*createShader)(GLenum) = nullptr;
    void (*shaderSource)(GLuint, GLsizei, const GLchar* const*, const GLint*) = nullptr;
    void (*compileShader)(GLuint) = nullptr;
    GLuint (*createProgram)() = nullptr;
    void (*attachShader)(GLuint, GLuint) = nullptr;
    void (*linkProgram)(GLuint) = nullptr;
    void (*genTextures)(GLsizei, GLuint*) = nullptr;
    void (*bindTexture)(GLenum, GLuint) = nullptr;
    void (*texParameteri)(GLenum, GLenum, GLint) = nullptr;
    void (*texImage2D)(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void*) = nullptr;
    void (*generateMipmap)(GLenum) = nullptr;
    void (*getIntegerv)(GLenum, GLint*) = nullptr;
    GLboolean (*isEnabled)(GLenum) = nullptr;
    void (*disable)(GLenum) = nullptr;
    void (*enable)(GLenum) = nullptr;
    void (*blendFunc)(GLenum, GLenum) = nullptr;
    void (*useProgram)(GLuint) = nullptr;
    void (*activeTexture)(GLenum) = nullptr;
    GLint (*getAttribLocation)(GLuint, const GLchar*) = nullptr;
    void (*bindBuffer)(GLenum, GLuint) = nullptr;
    void (*enableVertexAttribArray)(GLuint) = nullptr;
    void (*disableVertexAttribArray)(GLuint) = nullptr;
    void (*vertexAttribPointer)(GLuint, GLint, GLenum, GLboolean, GLsizei, const void*) = nullptr;
    void (*drawArrays)(GLenum, GLint, GLsizei) = nullptr;

    bool load() {
        void* lib = dlopen("libGLESv2.so", RTLD_LAZY);
        if (!lib) return false;
        auto sym = [lib](auto& fn, const char* name) {
            fn = reinterpret_cast<std::decay_t<decltype(fn)>>(dlsym(lib, name));
            return fn != nullptr;
        };
        return sym(createShader, "glCreateShader") &&
               sym(shaderSource, "glShaderSource") &&
               sym(compileShader, "glCompileShader") &&
               sym(createProgram, "glCreateProgram") &&
               sym(attachShader, "glAttachShader") &&
               sym(linkProgram, "glLinkProgram") &&
               sym(genTextures, "glGenTextures") &&
               sym(bindTexture, "glBindTexture") &&
               sym(texParameteri, "glTexParameteri") &&
               sym(texImage2D, "glTexImage2D") &&
               sym(generateMipmap, "glGenerateMipmap") &&
               sym(getIntegerv, "glGetIntegerv") &&
               sym(isEnabled, "glIsEnabled") &&
               sym(disable, "glDisable") &&
               sym(enable, "glEnable") &&
               sym(blendFunc, "glBlendFunc") &&
               sym(useProgram, "glUseProgram") &&
               sym(activeTexture, "glActiveTexture") &&
               sym(getAttribLocation, "glGetAttribLocation") &&
               sym(bindBuffer, "glBindBuffer") &&
               sym(enableVertexAttribArray, "glEnableVertexAttribArray") &&
               sym(disableVertexAttribArray, "glDisableVertexAttribArray") &&
               sym(vertexAttribPointer, "glVertexAttribPointer") &&
               sym(drawArrays, "glDrawArrays");
    }
};

using GetNameTagFn = std::string (*)(void*);
GetNameTagFn gOrigGetNameTag = nullptr;

using EglSwapFn = unsigned int (*)(void*, void*);
EglSwapFn gOrigSwap = nullptr;

GlApi gGl;
GLuint gTex = 0;
GLuint gProg = 0;
bool gInitTried = false;

void ensureGlAssets() {
    if (gInitTried) return;
    gInitTried = true;
    if (!gGl.load()) return;

    std::ifstream in(kRgbaPath, std::ios::binary);
    if (!in) return;
    std::uint32_t w = 0, h = 0;
    in.read(reinterpret_cast<char*>(&w), 4);
    in.read(reinterpret_cast<char*>(&h), 4);
    if (w == 0 || h == 0 || w > 4096 || h > 4096) return;

    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(w) * h * 4);
    in.read(reinterpret_cast<char*>(pixels.data()), static_cast<std::streamsize>(pixels.size()));
    if (!in) return;

    gGl.genTextures(1, &gTex);
    gGl.bindTexture(GL_TEXTURE_2D, gTex);
    gGl.texParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    gGl.texParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    gGl.texParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    gGl.texParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    gGl.texImage2D(GL_TEXTURE_2D, 0, GL_RGBA, static_cast<GLsizei>(w), static_cast<GLsizei>(h),
                   0, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    gGl.generateMipmap(GL_TEXTURE_2D);

    static constexpr const char* kVert =
        "attribute vec2 aPos; attribute vec2 aUv; varying vec2 vUv;"
        "void main(){ vUv = aUv; gl_Position = vec4(aPos, 0.0, 1.0); }";
    static constexpr const char* kFrag =
        "precision mediump float; varying vec2 vUv; uniform sampler2D uTex;"
        "void main(){ gl_FragColor = texture2D(uTex, vUv); }";

    GLuint vs = gGl.createShader(GL_VERTEX_SHADER);
    gGl.shaderSource(vs, 1, &kVert, nullptr);
    gGl.compileShader(vs);
    GLuint fs = gGl.createShader(GL_FRAGMENT_SHADER);
    gGl.shaderSource(fs, 1, &kFrag, nullptr);
    gGl.compileShader(fs);

    gProg = gGl.createProgram();
    gGl.attachShader(gProg, vs);
    gGl.attachShader(gProg, fs);
    gGl.linkProgram(gProg);
}

unsigned int HookedEglSwap(void* dpy, void* surf) {
    ensureGlAssets();
    if (gTex != 0 && gProg != 0) {
        GLint vp[4] = {0, 0, 0, 0};
        gGl.getIntegerv(GL_VIEWPORT, vp);
        if (vp[2] > 0 && vp[3] > 0) {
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
            GLboolean prevBlend = gGl.isEnabled(GL_BLEND);
            GLboolean prevDepth = gGl.isEnabled(GL_DEPTH_TEST);
            gGl.getIntegerv(GL_CURRENT_PROGRAM, &prevProg);
            gGl.getIntegerv(GL_TEXTURE_BINDING_2D, &prevTex);

            gGl.disable(GL_DEPTH_TEST);
            gGl.enable(GL_BLEND);
            gGl.blendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            gGl.useProgram(gProg);
            gGl.activeTexture(GL_TEXTURE0);
            gGl.bindTexture(GL_TEXTURE_2D, gTex);
            const GLint locPos = gGl.getAttribLocation(gProg, "aPos");
            const GLint locUv = gGl.getAttribLocation(gProg, "aUv");
            gGl.bindBuffer(GL_ARRAY_BUFFER, 0);
            gGl.enableVertexAttribArray(static_cast<GLuint>(locPos));
            gGl.enableVertexAttribArray(static_cast<GLuint>(locUv));
            gGl.vertexAttribPointer(static_cast<GLuint>(locPos), 2, GL_FLOAT, GL_FALSE, 16, verts);
            gGl.vertexAttribPointer(static_cast<GLuint>(locUv), 2, GL_FLOAT, GL_FALSE, 16, verts + 2);
            gGl.drawArrays(GL_TRIANGLE_STRIP, 0, 4);
            gGl.disableVertexAttribArray(static_cast<GLuint>(locPos));
            gGl.disableVertexAttribArray(static_cast<GLuint>(locUv));

            gGl.bindTexture(GL_TEXTURE_2D, static_cast<GLuint>(prevTex));
            gGl.useProgram(static_cast<GLuint>(prevProg));
            if (!prevBlend) gGl.disable(GL_BLEND);
            if (prevDepth) gGl.enable(GL_DEPTH_TEST);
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
