#include "GLRenderbuffer.hpp"
#include "../Renderer.hpp"
#include "../OpenGL.hpp"
#include "../../Compositor.hpp"
#include "../Framebuffer.hpp"
#include "GLFramebuffer.hpp"
#include "../Renderbuffer.hpp"
#include <hyprutils/memory/SharedPtr.hpp>
#include <hyprutils/signal/Listener.hpp>
#include <hyprutils/signal/Signal.hpp>

#include <dlfcn.h>
#include <drm_fourcc.h>
#include <cstring>

using namespace Render::GL;

CGLRenderbuffer::~CGLRenderbuffer() {
    if (!Core::compositor() || Core::compositor()->m_isShuttingDown || !Render::renderer() || !Render::GL::gl())
        return;

    Render::GL::gl()->makeEGLCurrent();

    if (m_framebuffer)
        m_framebuffer->release();

    if (m_rbo)
        glDeleteRenderbuffers(1, &m_rbo);

    if (m_image != EGL_NO_IMAGE_KHR)
        Render::GL::gl()->m_proc.eglDestroyImageKHR(Render::GL::gl()->m_eglDisplay, m_image);
}

CGLRenderbuffer::CGLRenderbuffer(SP<Aquamarine::IBuffer> buffer, uint32_t format) : IRenderbuffer(buffer, format) {
    Render::GL::gl()->makeEGLCurrent();
    CFramebufferBindingGuard bindings{Render::GL::gl()};
    const bool               shm = buffer->type() == Aquamarine::BUFFER_TYPE_SHM;
    Aquamarine::SDMABUFAttrs dma{};
    if (!shm) {
        dma     = buffer->dmabuf();
        m_image = Render::GL::gl()->createEGLImage(dma);
        if (m_image == EGL_NO_IMAGE_KHR) {
            LOG(Log::ERR, "rb: createEGLImage failed");
            return;
        }
    } else {
        const auto attrs = buffer->shm();
        if (!attrs.success || attrs.stride < static_cast<int>(buffer->size.x * 4) ||
            (attrs.format != DRM_FORMAT_XRGB8888 && attrs.format != DRM_FORMAT_ARGB8888 && attrs.format != DRM_FORMAT_XBGR8888 && attrs.format != DRM_FORMAT_ABGR8888)) {
            LOG(Log::ERR, "rb: invalid or unsupported SHM buffer attributes");
            return;
        }
        m_shm       = true;
        m_shmFormat = attrs.format;
        dma.format  = attrs.format;
    }

    glGenRenderbuffers(1, &m_rbo);
    glBindRenderbuffer(GL_RENDERBUFFER, m_rbo);
    if (shm)
        glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, static_cast<GLsizei>(buffer->size.x), static_cast<GLsizei>(buffer->size.y));
    else
        Render::GL::gl()->m_proc.glEGLImageTargetRenderbufferStorageOES(GL_RENDERBUFFER, m_image);
    glBindRenderbuffer(GL_RENDERBUFFER, 0);

    m_framebuffer = makeShared<CGLFramebuffer>();
    glGenFramebuffers(1, &GLFB(m_framebuffer)->m_fb);
    GLFB(m_framebuffer)->m_fbAllocated = true;
    m_framebuffer->m_size              = buffer->size;
    m_framebuffer->m_drmFormat         = dma.format;
    m_framebuffer->bind();
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, m_rbo);

    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        LOG(Log::ERR, "rbo: glCheckFramebufferStatus failed");
        return;
    }

    m_listeners.destroyBuffer = buffer->events.destroy.listen([this] { Render::renderer()->onRenderbufferDestroy(this); });

    m_good = true;
}

void CGLRenderbuffer::bind() {
    Render::GL::gl()->makeEGLCurrent();
    m_framebuffer->bind();
}

void CGLRenderbuffer::unbind() {
    if (m_shm) {
        auto buffer = m_hlBuffer.lock();
        if (buffer) {
            auto         data     = buffer->beginDataPtr(0);
            auto*        pixels   = std::get<0>(data);
            const size_t length   = std::get<2>(data);
            const auto   attrs    = buffer->shm();
            const size_t width    = static_cast<size_t>(buffer->size.x);
            const size_t height   = static_cast<size_t>(buffer->size.y);
            const size_t rowBytes = width * 4;
            if (pixels && attrs.success && attrs.stride >= static_cast<int>(rowBytes) && length >= static_cast<size_t>(attrs.stride) * height) {
                std::vector<uint8_t> readback(rowBytes * height);
                glReadPixels(0, 0, static_cast<GLsizei>(width), static_cast<GLsizei>(height), GL_RGBA, GL_UNSIGNED_BYTE, readback.data());
                size_t nonZeroRGBPixels = 0;
                for (size_t i = 0; i + 3 < readback.size(); i += 4) {
                    if (readback[i] || readback[i + 1] || readback[i + 2])
                        ++nonZeroRGBPixels;
                }
                if (nonZeroRGBPixels == 0)
                    LOG(Log::DEBUG, "rb: SHM readback is black");
                else
                    LOG(Log::INFO, "rb: SHM readback verified with {} non-zero RGB pixels", nonZeroRGBPixels);

                for (size_t y = 0; y < height; ++y) {
                    const auto* src = readback.data() + (height - 1 - y) * rowBytes;
                    auto*       dst = pixels + y * static_cast<size_t>(attrs.stride);
                    for (size_t x = 0; x < width; ++x) {
                        const auto* s = src + x * 4;
                        auto*       d = dst + x * 4;
                        if (m_shmFormat == DRM_FORMAT_XRGB8888 || m_shmFormat == DRM_FORMAT_ARGB8888) {
                            d[0] = s[2];
                            d[1] = s[1];
                            d[2] = s[0];
                            d[3] = m_shmFormat == DRM_FORMAT_XRGB8888 ? 0xFF : s[3];
                        } else {
                            d[0] = s[0];
                            d[1] = s[1];
                            d[2] = s[2];
                            d[3] = m_shmFormat == DRM_FORMAT_XBGR8888 ? 0xFF : s[3];
                        }
                    }
                }
            } else {
                LOG(Log::ERR, "rb: SHM readback buffer mapping or stride is invalid");
            }
            buffer->endDataPtr();
        }
    }
    GLFB(m_framebuffer)->unbind();
}
