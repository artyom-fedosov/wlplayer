// Surfaces, bottom to top: surface() (background, gets the pointer),
// video_surface() (for waylandsink), the overlay strip along the bottom.
module;

#include <libdecor.h>
#include <wayland-client.h>
#include <wayland-cursor.h>

export module wayland;

import std;

export namespace player {

// Linux evdev codes (linux/input-event-codes.h).
namespace key {
inline constexpr std::uint32_t esc   = 1;
inline constexpr std::uint32_t minus = 12;
inline constexpr std::uint32_t equal = 13; // the "+" key on US layouts
inline constexpr std::uint32_t q     = 16;
inline constexpr std::uint32_t f     = 33;
inline constexpr std::uint32_t m     = 50;
inline constexpr std::uint32_t space = 57;
inline constexpr std::uint32_t kp_minus = 74;
inline constexpr std::uint32_t kp_plus  = 78;
inline constexpr std::uint32_t home  = 102;
inline constexpr std::uint32_t up    = 103;
inline constexpr std::uint32_t left  = 105;
inline constexpr std::uint32_t right = 106;
inline constexpr std::uint32_t end   = 107;
inline constexpr std::uint32_t down  = 108;
// The digit row: 1..9 are 2..10, then 0 is 11.
inline constexpr std::uint32_t digit_1 = 2;
inline constexpr std::uint32_t digit_0 = 11;
} // namespace key

namespace button {
inline constexpr std::uint32_t left = 0x110;
} // namespace button

struct PointerEvent {
    enum class Type { enter, leave, motion, press, release, scroll };
    Type          type;
    double        x = 0; // surface() coordinates
    double        y = 0;
    std::uint32_t button = 0;
    double        scroll = 0; // wheel steps, + = down
};

class Window {
public:
    using ResizeFn = std::function<void(int, int)>;
    using KeyFn    = std::function<void(std::uint32_t)>;
    using PointerFn = std::function<void(const PointerEvent&)>;
    // Premultiplied ARGB8888 (CAIRO_FORMAT_ARGB32).
    using PaintFn  = std::function<void(std::uint8_t* pixels, int width, int height, int stride)>;

    explicit Window(const std::string& title, int width = 1280, int height = 720);
    ~Window();

    Window(const Window&)            = delete;
    Window& operator=(const Window&) = delete;

    wl_display* display() const { return display_; }
    wl_surface* surface() const { return surface_; }
    wl_surface* video_surface() const { return video_surface_; }
    int width() const { return width_; }
    int height() const { return height_; }
    bool running() const { return running_; }
    void close() { running_ = false; }
    void toggle_fullscreen();

    void on_resize(ResizeFn fn) { on_resize_ = std::move(fn); }
    void on_key(KeyFn fn) { on_key_ = std::move(fn); }
    void on_pointer(PointerFn fn) { on_pointer_ = std::move(fn); }

    void show_overlay(int height, const PaintFn& paint);
    void hide_overlay();
    bool overlay_visible() const { return overlay_visible_; }

    int  fd() const;
    bool prepare_read();
    void read_events();
    void cancel_read();
    void dispatch_pending();
    void flush();
    void dispatch_decorations();

private:
    friend struct Listeners;

    void configure(libdecor_configuration* config);
    void redraw_background();
    void place_overlay();
    void set_cursor(std::uint32_t serial);
    void pointer_event(PointerEvent::Type type, double x, double y, std::uint32_t button = 0);

    wl_display*     display_    = nullptr;
    wl_registry*    registry_   = nullptr;
    wl_compositor*  compositor_ = nullptr;
    wl_shm*         shm_        = nullptr;
    wl_seat*        seat_       = nullptr;
    wl_keyboard*    keyboard_   = nullptr;
    wl_pointer*     pointer_    = nullptr;
    wl_subcompositor* subcompositor_ = nullptr;
    wl_surface*     surface_    = nullptr;
    wl_buffer*      buffer_     = nullptr;

    wl_surface*     video_surface_    = nullptr;
    wl_subsurface*  video_subsurface_ = nullptr;
    wl_buffer*      video_buffer_     = nullptr; // 1x1 transparent: maps the subsurface

    wl_surface*     overlay_surface_    = nullptr;
    wl_subsurface*  overlay_subsurface_ = nullptr;
    int             overlay_height_     = 0;
    int             overlay_y_          = -1;
    bool            overlay_visible_    = false;

    wl_cursor_theme* cursor_theme_   = nullptr;
    wl_surface*      cursor_surface_ = nullptr;
    wl_surface*      pointer_focus_  = nullptr;
    double           pointer_x_      = 0;
    double           pointer_y_      = 0;
    libdecor*       decor_      = nullptr;
    libdecor_frame* frame_      = nullptr;

    int  width_;
    int  height_;
    int  buffer_width_  = 0;
    int  buffer_height_ = 0;
    bool running_    = true;
    bool configured_ = false;
    bool fullscreen_ = false;

    ResizeFn on_resize_;
    KeyFn    on_key_;
    PointerFn on_pointer_;
};

} // namespace player
