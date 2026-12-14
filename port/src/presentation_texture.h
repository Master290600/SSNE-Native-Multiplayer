#pragma once

#include "presentation_gl.h"
#include <cstdint>
#include <cstring>
#include <vector>

namespace port {

struct TextureBackend {
    void* context = nullptr;
    uint64_t (*upload)(void*, int, int, const void*) = nullptr;
    void (*release)(void*, uint64_t) = nullptr;
};
inline TextureBackend texture_backend;

inline void* texture_context() {
    return texture_backend.context ? texture_backend.context : SDL_GL_GetCurrentContext();
}

inline uint64_t upload_texture_rgba(int width, int height, const void* rgba, int pitch = 0) {
    if (width <= 0 || height <= 0 || !rgba || (pitch && pitch < width * 4)) return 0;
    if (texture_backend.context) {
        if (!pitch || pitch == width * 4)
            return texture_backend.upload(texture_backend.context, width, height, rgba);
        std::vector<uint32_t> packed(size_t(width) * height);
        for (int y = 0; y < height; ++y)
            std::memcpy(packed.data() + size_t(y) * width, static_cast<const uint8_t*>(rgba) + size_t(y) * pitch,
                        size_t(width) * 4);
        return texture_backend.upload(texture_backend.context, width, height, packed.data());
    }
    GLint previous = 0, previous_pitch = 0;
    GLuint texture = 0;
    gl::GetIntegerv(GL_TEXTURE_BINDING_2D, &previous);
    gl::GetIntegerv(GL_UNPACK_ROW_LENGTH, &previous_pitch);
    gl::GenTextures(1, &texture);
    gl::BindTexture(GL_TEXTURE_2D, texture);
    gl::TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    gl::TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    gl::TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    gl::TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    gl::PixelStorei(GL_UNPACK_ROW_LENGTH, pitch / 4);
    gl::TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    gl::PixelStorei(GL_UNPACK_ROW_LENGTH, previous_pitch);
    gl::BindTexture(GL_TEXTURE_2D, GLuint(previous));
    return texture;
}

inline void release_texture(uint64_t texture) {
    if (!texture) return;
    if (texture_backend.context) texture_backend.release(texture_backend.context, texture);
    else {
        const GLuint gl_texture = GLuint(texture);
        gl::DeleteTextures(1, &gl_texture);
    }
}

} // namespace port

