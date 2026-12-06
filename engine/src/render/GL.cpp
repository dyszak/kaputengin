#include "kaput/render/GL.h"

#include "kaput/core/Log.h"

namespace kaput::gl {

#define KAPUT_GL_DEFINE(ret, name, params) PFN_##name name = nullptr;
KAPUT_GL_FUNCTIONS(KAPUT_GL_DEFINE)
#undef KAPUT_GL_DEFINE

bool load(LoadProc getProcAddress) {
    bool ok = true;
#define KAPUT_GL_LOAD(ret, name, params) \
    name = reinterpret_cast<PFN_##name>(getProcAddress("gl" #name)); \
    if (!name) { \
        log::error("Missing OpenGL function: gl{}", #name); \
        ok = false; \
    }
    KAPUT_GL_FUNCTIONS(KAPUT_GL_LOAD)
#undef KAPUT_GL_LOAD
    return ok;
}

} // namespace kaput::gl
