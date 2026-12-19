#pragma once

#include <glad/glad.h>

namespace MapEditor::Rendering {

/**
 * RAII guard saving/restoring OpenGL state modified by MinimapRenderer.
 */
struct MinimapGlStateGuard {
  GLint fbo = 0;
  GLint viewport[4] = {0, 0, 0, 0};
  GLint program = 0;
  GLint vao = 0;
  GLint vbo = 0;
  GLint active_tex = GL_TEXTURE0;
  GLint tex0_2d = 0;
  GLint tex1_1d = 0;
  GLint unpack_align = 4;
  GLboolean blend = GL_FALSE;
  GLboolean cull = GL_FALSE;
  GLboolean depth = GL_FALSE;
  GLboolean scissor = GL_FALSE;
  GLint blend_src_rgb = GL_ONE;
  GLint blend_dst_rgb = GL_ZERO;
  GLint blend_src_a = GL_ONE;
  GLint blend_dst_a = GL_ZERO;

  MinimapGlStateGuard() {
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &fbo);
    glGetIntegerv(GL_VIEWPORT, viewport);
    glGetIntegerv(GL_CURRENT_PROGRAM, &program);
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vao);
    glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &vbo);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &active_tex);
    glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &tex0_2d);
    glActiveTexture(GL_TEXTURE1);
    glGetIntegerv(GL_TEXTURE_BINDING_1D, &tex1_1d);
    glGetIntegerv(GL_UNPACK_ALIGNMENT, &unpack_align);
    blend = glIsEnabled(GL_BLEND);
    cull = glIsEnabled(GL_CULL_FACE);
    depth = glIsEnabled(GL_DEPTH_TEST);
    scissor = glIsEnabled(GL_SCISSOR_TEST);
    glGetIntegerv(GL_BLEND_SRC_RGB, &blend_src_rgb);
    glGetIntegerv(GL_BLEND_DST_RGB, &blend_dst_rgb);
    glGetIntegerv(GL_BLEND_SRC_ALPHA, &blend_src_a);
    glGetIntegerv(GL_BLEND_DST_ALPHA, &blend_dst_a);
  }

  ~MinimapGlStateGuard() {
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_1D, static_cast<GLuint>(tex1_1d));
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(tex0_2d));
    glActiveTexture(static_cast<GLenum>(active_tex));
    glPixelStorei(GL_UNPACK_ALIGNMENT, unpack_align);
    glBindVertexArray(static_cast<GLuint>(vao));
    glBindBuffer(GL_ARRAY_BUFFER, static_cast<GLuint>(vbo));
    glUseProgram(static_cast<GLuint>(program));
    glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(fbo));
    glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
    glBlendFuncSeparate(blend_src_rgb, blend_dst_rgb, blend_src_a, blend_dst_a);
    if (blend) glEnable(GL_BLEND); else glDisable(GL_BLEND);
    if (cull) glEnable(GL_CULL_FACE); else glDisable(GL_CULL_FACE);
    if (depth) glEnable(GL_DEPTH_TEST); else glDisable(GL_DEPTH_TEST);
    if (scissor) glEnable(GL_SCISSOR_TEST); else glDisable(GL_SCISSOR_TEST);
  }
};

} // namespace MapEditor::Rendering
