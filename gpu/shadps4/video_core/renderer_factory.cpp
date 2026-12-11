// SPDX-License-Identifier: GPL-2.0-or-later

#include "dcp_renderer.h"
#include "video_core/renderer_backend.h"
#include "video_core/renderer_null/null_backend.h"
#ifndef __ANDROID__
#include "video_core/renderer_opengl/gl_presenter.h"
#endif
#include "video_core/renderer_vulkan/vk_presenter.h"

namespace VideoCore {

std::unique_ptr<PresenterBackend> CreatePresenter(Frontend::WindowSDL* window,
                                                  AmdGpu::Liverpool* liverpool) {
    if (!window) {
        return CreateNullPresenter(liverpool);
    }
#ifdef __ANDROID__
    return std::make_unique<Vulkan::Presenter>(*window, liverpool);
#else
    if (DcpRenderer::Active() == DcpRenderer::Backend::Vulkan) {
        return std::make_unique<Vulkan::Presenter>(*window, liverpool);
    }
    return std::make_unique<OpenGL::Presenter>(*window, liverpool);
#endif
}

} // namespace VideoCore
