#include <SDL3/SDL.h>
#include <cstdio>
#include <expected>
#include <ranges>
#include <vector>

auto main() -> int {
    const auto version = std::expected<int, int>(SDL_GetVersion());
    const auto versions = std::views::single(*version) | std::ranges::to<std::vector>();
    if (versions.front() != SDL_VERSION) { return 1; }

    auto* const surface = SDL_CreateSurface(32, 32, SDL_PIXELFORMAT_RGBA32);
    if (!surface) { return 2; }
    auto* const renderer = SDL_CreateSoftwareRenderer(surface);
    auto pixel = SDL_Color{};
    const auto ok =
        renderer != nullptr && SDL_SetRenderDrawColor(renderer, 17, 42, 63, 255)
        && SDL_RenderClear(renderer) && SDL_RenderPresent(renderer)
        && SDL_ReadSurfacePixel(surface, 10, 10, &pixel.r, &pixel.g, &pixel.b, &pixel.a);
    SDL_DestroyRenderer(renderer);
    SDL_DestroySurface(surface);
    if (!ok || pixel.r != 17 || pixel.g != 42 || pixel.b != 63 || pixel.a != 255) {
        std::puts(SDL_GetError());
        return 3;
    }
    std::printf("SDL %d software renderer verified\n", versions.front());
    return 0;
}
