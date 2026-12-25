#include "platform/sdl_video.h"

#if defined(CATA_SDL)

#    include <SDL3/SDL.h>
#    include <cstdlib>

auto use_offscreen_video_driver_for_headless_sdl() -> offscreen_sdl_hint_result {
    // The headless engine draws nothing, so it must run where there is no display: a server, a
    // remote session or a locked desktop. SDL's Metal backend asks the video driver for a view, so
    // macOS keeps its own driver. D3D12 ignores the driver and the offscreen one provides Vulkan.
#    if !defined(__APPLE__) && !defined(__ANDROID__)
    if (std::getenv("SDL_VIDEO_DRIVER") != nullptr || std::getenv("SDL_VIDEODRIVER") != nullptr) {
        return offscreen_sdl_hint_result::skipped;
    }

    return SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen")
             ? offscreen_sdl_hint_result::applied
             : offscreen_sdl_hint_result::failed;
#    else
    return offscreen_sdl_hint_result::skipped;
#    endif
}

#endif
