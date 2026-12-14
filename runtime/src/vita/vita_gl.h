// Shared vitaGL context and 2D quad blit helpers for gpu_vita.cpp and d3d_vita.cpp.
#pragma once
#include <vitaGL.h>

#include <cstdint>

namespace vita_gl {

constexpr int kScreenW = 960;
constexpr int kScreenH = 544;

// Initializes vitaGL once (960x544, no MSAA, 16 MB RAM threshold). Returns true if ready.
bool ensure_init();

// Compiles and links a Cg vertex + fragment shader pair, binding `attribs[i]` to location `i`.
GLuint compile_program(const char *vs_src, const char *fs_src, const char *const *attribs, int nattrs);

// Draws a textured quad into the given OpenGL viewport (x, y from bottom-left) with UVs [u0..u1, v0..v1].
// Disables depth test, depth write, and culling. If `alpha_blend` is true, composites with SRC_ALPHA / ONE_MINUS_SRC_ALPHA.
void blit_quad(GLuint tex, float u0, float v0, float u1, float v1, int vx, int vy, int vw, int vh,
               bool alpha_blend = false);

// Computes the aspect-preserving OpenGL viewport (x, y from bottom-left, w, h) inside 960x544
// for a content rectangle of size cw x ch.
void fit_viewport(uint32_t cw, uint32_t ch, int *vx, int *vy, int *vw, int *vh);

}  // namespace vita_gl
