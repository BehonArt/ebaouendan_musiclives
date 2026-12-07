// RecompLauncher draws its achievement pop-ups in a window of its own, which a
// fullscreen game hides: SDL makes a focused fullscreen window topmost, and
// Windows can hand a borderless OpenGL window that covers the screen the display
// to itself. While connected to the launcher, the fullscreen window is kept not
// topmost, with a 1 px border (the usual way round the second), so the pop-ups
// show. Not connected, fullscreen is as before.
#include "eba.h"
#include "display.h"
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <SDL3/SDL.h>
#endif

namespace eba {

void rla_overlay_window() {
#ifdef _WIN32
    SDL_Window* win = display_window();
    if (!win || !(SDL_GetWindowFlags(win) & SDL_WINDOW_FULLSCREEN)) return;   // (SDL restores the style on leaving)
    SDL_SetHint(SDL_HINT_WINDOW_ALLOW_TOPMOST, "0");
    HWND h = (HWND)SDL_GetPointerProperty(SDL_GetWindowProperties(win), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr);
    if (!h) return;
    LONG_PTR style = GetWindowLongPtrW(h, GWL_STYLE);
    bool topmost = GetWindowLongPtrW(h, GWL_EXSTYLE) & WS_EX_TOPMOST;
    if ((style & WS_BORDER) && !topmost) return;
    SetWindowLongPtrW(h, GWL_STYLE, style | WS_BORDER);
    SetWindowPos(h, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    nds_note("eba rla: fullscreen kept below the launcher's pop-ups");
#endif
}

}  // namespace eba
