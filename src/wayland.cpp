// wayland-client.h's request wrappers are TU-local static inlines: they must
// stay out of the module interface.
module;

#include <sys/mman.h>
#include <unistd.h>

#include <libdecor.h>
#include <wayland-client.h>
#include <wayland-cursor.h>

module wayland;

import std;

namespace player {

namespace {
void release_keyboard(wl_keyboard* kb)
{
    if (wl_keyboard_get_version(kb) >= WL_KEYBOARD_RELEASE_SINCE_VERSION)
        wl_keyboard_release(kb);
    else
        wl_keyboard_destroy(kb);
}

void release_pointer(wl_pointer* p)
{
    if (wl_pointer_get_version(p) >= WL_POINTER_RELEASE_SINCE_VERSION)
        wl_pointer_release(p);
    else
        wl_pointer_destroy(p);
}

struct ShmBuffer {
    wl_buffer*  buffer = nullptr;
    void*       data   = nullptr;
    std::size_t size   = 0;
};

ShmBuffer create_shm_buffer(wl_shm* shm, int width, int height)
{
    const int stride = width * 4;
    const std::size_t size = static_cast<std::size_t>(stride) * height;

    const int fd = memfd_create("player-shm", MFD_CLOEXEC);
    if (fd < 0 || ftruncate(fd, static_cast<off_t>(size)) < 0) {
        if (fd >= 0) ::close(fd);
        throw std::runtime_error("cannot allocate shm buffer");
    }
    // Zero-filled: transparent.
    void* data = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (data == MAP_FAILED) {
        ::close(fd);
        throw std::runtime_error("cannot map shm buffer");
    }
    wl_shm_pool* pool = wl_shm_create_pool(shm, fd, static_cast<std::int32_t>(size));
    wl_buffer* buffer = wl_shm_pool_create_buffer(pool, 0, width, height, stride,
                                                  WL_SHM_FORMAT_ARGB8888);
    wl_shm_pool_destroy(pool);
    ::close(fd);
    return {buffer, data, size};
}

void destroy_shm_buffer(const ShmBuffer& b)
{
    wl_buffer_destroy(b.buffer);
    munmap(b.data, b.size);
}

// Overlay buffers are used once, freed on release.
void overlay_buffer_release(void* data, wl_buffer*)
{
    auto* b = static_cast<ShmBuffer*>(data);
    destroy_shm_buffer(*b);
    delete b;
}
constexpr wl_buffer_listener overlay_buffer_listener{.release = overlay_buffer_release};
} // namespace

struct Listeners {
    static Window* self(void* data) { return static_cast<Window*>(data); }

    static void global(void* data, wl_registry* reg, std::uint32_t name,
                       const char* iface, std::uint32_t version)
    {
        auto* w = self(data);
        const std::string_view i{iface};
        if (i == wl_compositor_interface.name) {
            w->compositor_ = static_cast<wl_compositor*>(
                wl_registry_bind(reg, name, &wl_compositor_interface, std::min(version, 4u)));
        } else if (i == wl_subcompositor_interface.name) {
            w->subcompositor_ = static_cast<wl_subcompositor*>(
                wl_registry_bind(reg, name, &wl_subcompositor_interface, 1));
        } else if (i == wl_shm_interface.name) {
            w->shm_ = static_cast<wl_shm*>(wl_registry_bind(reg, name, &wl_shm_interface, 1));
        } else if (i == wl_seat_interface.name && !w->seat_) {
            w->seat_ = static_cast<wl_seat*>(
                wl_registry_bind(reg, name, &wl_seat_interface, std::min(version, 5u)));
            wl_seat_add_listener(w->seat_, &seat, w);
        }
    }
    static void global_remove(void*, wl_registry*, std::uint32_t) {}

    static void decor_error(libdecor*, libdecor_error, const char* message)
    {
        // libdecor errors are protocol-level and unrecoverable.
        std::cerr << "libdecor error: " << message << '\n';
        std::terminate();
    }
    static void frame_configure(libdecor_frame*, libdecor_configuration* config, void* data)
    {
        self(data)->configure(config);
    }
    static void frame_close(libdecor_frame*, void* data) { self(data)->running_ = false; }
    static void frame_commit(libdecor_frame*, void* data)
    {
        wl_surface_commit(self(data)->surface_);
    }
    static void frame_dismiss_popup(libdecor_frame*, const char*, void*) {}

    static void seat_caps(void* data, wl_seat* s, std::uint32_t caps)
    {
        auto* w = self(data);
        const bool has_kb = caps & WL_SEAT_CAPABILITY_KEYBOARD;
        if (has_kb && !w->keyboard_) {
            w->keyboard_ = wl_seat_get_keyboard(s);
            wl_keyboard_add_listener(w->keyboard_, &keyboard, w);
        } else if (!has_kb && w->keyboard_) {
            release_keyboard(w->keyboard_);
            w->keyboard_ = nullptr;
        }
        const bool has_pointer = caps & WL_SEAT_CAPABILITY_POINTER;
        if (has_pointer && !w->pointer_) {
            w->pointer_ = wl_seat_get_pointer(s);
            wl_pointer_add_listener(w->pointer_, &pointer, w);
        } else if (!has_pointer && w->pointer_) {
            release_pointer(w->pointer_);
            w->pointer_       = nullptr;
            w->pointer_focus_ = nullptr;
        }
    }
    static void seat_name(void*, wl_seat*, const char*) {}

    static void kb_keymap(void*, wl_keyboard*, std::uint32_t, std::int32_t fd, std::uint32_t)
    {
        ::close(fd); // we use raw evdev codes, no xkbcommon
    }
    static void kb_enter(void*, wl_keyboard*, std::uint32_t, wl_surface*, wl_array*) {}
    static void kb_leave(void*, wl_keyboard*, std::uint32_t, wl_surface*) {}
    static void kb_key(void* data, wl_keyboard*, std::uint32_t, std::uint32_t,
                       std::uint32_t key, std::uint32_t state)
    {
        auto* w = self(data);
        if (state == WL_KEYBOARD_KEY_STATE_PRESSED && w->on_key_)
            w->on_key_(key);
    }
    static void kb_modifiers(void*, wl_keyboard*, std::uint32_t, std::uint32_t, std::uint32_t,
                             std::uint32_t, std::uint32_t) {}
    static void kb_repeat(void*, wl_keyboard*, std::int32_t, std::int32_t) {}

    // libdecor handles its decoration surfaces itself.
    static void ptr_enter(void* data, wl_pointer*, std::uint32_t serial, wl_surface* surface,
                          wl_fixed_t x, wl_fixed_t y)
    {
        auto* w = self(data);
        if (surface != w->surface_ && surface != w->overlay_surface_) {
            w->pointer_focus_ = nullptr;
            return;
        }
        w->pointer_focus_ = surface;
        w->set_cursor(serial);
        w->pointer_event(PointerEvent::Type::enter, wl_fixed_to_double(x), wl_fixed_to_double(y));
    }
    static void ptr_leave(void* data, wl_pointer*, std::uint32_t, wl_surface* surface)
    {
        auto* w = self(data);
        if (!w->pointer_focus_ || surface != w->pointer_focus_)
            return;
        w->pointer_focus_ = nullptr;
        if (w->on_pointer_)
            w->on_pointer_({.type = PointerEvent::Type::leave, .x = w->pointer_x_,
                            .y = w->pointer_y_, .button = 0, .scroll = 0});
    }
    static void ptr_motion(void* data, wl_pointer*, std::uint32_t, wl_fixed_t x, wl_fixed_t y)
    {
        auto* w = self(data);
        if (w->pointer_focus_)
            w->pointer_event(PointerEvent::Type::motion, wl_fixed_to_double(x),
                             wl_fixed_to_double(y));
    }
    static void ptr_button(void* data, wl_pointer*, std::uint32_t, std::uint32_t,
                           std::uint32_t button, std::uint32_t state)
    {
        auto* w = self(data);
        if (!w->pointer_focus_ || !w->on_pointer_)
            return;
        w->on_pointer_({.type = state == WL_POINTER_BUTTON_STATE_PRESSED
                                    ? PointerEvent::Type::press
                                    : PointerEvent::Type::release,
                        .x = w->pointer_x_, .y = w->pointer_y_, .button = button, .scroll = 0});
    }
    // A wheel step is 10 units.
    static void ptr_axis(void* data, wl_pointer*, std::uint32_t, std::uint32_t axis,
                         wl_fixed_t value)
    {
        auto* w = self(data);
        if (!w->pointer_focus_ || !w->on_pointer_ || axis != WL_POINTER_AXIS_VERTICAL_SCROLL)
            return;
        w->on_pointer_({.type = PointerEvent::Type::scroll, .x = w->pointer_x_,
                        .y = w->pointer_y_, .button = 0,
                        .scroll = wl_fixed_to_double(value) / 10.0});
    }
    static void ptr_frame(void*, wl_pointer*) {}
    static void ptr_axis_source(void*, wl_pointer*, std::uint32_t) {}
    static void ptr_axis_stop(void*, wl_pointer*, std::uint32_t, std::uint32_t) {}
    static void ptr_axis_discrete(void*, wl_pointer*, std::uint32_t, std::int32_t) {}
    static void ptr_axis_value120(void*, wl_pointer*, std::uint32_t, std::int32_t) {}
    static void ptr_axis_relative_direction(void*, wl_pointer*, std::uint32_t, std::uint32_t) {}

    static constexpr wl_registry_listener registry{
        .global = global, .global_remove = global_remove};
    static constexpr wl_seat_listener seat{.capabilities = seat_caps, .name = seat_name};
    static constexpr wl_keyboard_listener keyboard{
        .keymap      = kb_keymap,
        .enter       = kb_enter,
        .leave       = kb_leave,
        .key         = kb_key,
        .modifiers   = kb_modifiers,
        .repeat_info = kb_repeat,
    };
    static constexpr wl_pointer_listener pointer{
        .enter                   = ptr_enter,
        .leave                   = ptr_leave,
        .motion                  = ptr_motion,
        .button                  = ptr_button,
        .axis                    = ptr_axis,
        .frame                   = ptr_frame,
        .axis_source             = ptr_axis_source,
        .axis_stop               = ptr_axis_stop,
        .axis_discrete           = ptr_axis_discrete,
        .axis_value120           = ptr_axis_value120,
        .axis_relative_direction = ptr_axis_relative_direction,
    };
    // libdecor keeps pointers to these, so they need static storage.
    // Value-initialise first so the reserved* slots are null.
    static inline libdecor_interface decor = [] {
        libdecor_interface i{};
        i.error = decor_error;
        return i;
    }();
    static inline libdecor_frame_interface frame = [] {
        libdecor_frame_interface i{};
        i.configure     = frame_configure;
        i.close         = frame_close;
        i.commit        = frame_commit;
        i.dismiss_popup = frame_dismiss_popup;
        return i;
    }();
};

Window::Window(const std::string& title, int width, int height)
    : width_{width}, height_{height}
{
    display_ = wl_display_connect(nullptr);
    if (!display_)
        throw std::runtime_error("cannot connect to Wayland display (is WAYLAND_DISPLAY set?)");

    registry_ = wl_display_get_registry(display_);
    wl_registry_add_listener(registry_, &Listeners::registry, this);
    wl_display_roundtrip(display_);

    if (!compositor_ || !shm_ || !subcompositor_)
        throw std::runtime_error("compositor lacks wl_compositor / wl_shm / wl_subcompositor");

    surface_ = wl_compositor_create_surface(compositor_);

    // Desync: updated by their own commits. Later ones stack above.
    video_surface_    = wl_compositor_create_surface(compositor_);
    video_subsurface_ = wl_subcompositor_get_subsurface(subcompositor_, video_surface_, surface_);
    wl_subsurface_set_desync(video_subsurface_);
    // Shown (with its children, the video) only with a buffer: a transparent
    // 1x1 one; children are not clipped. No input region.
    wl_region* empty = wl_compositor_create_region(compositor_);
    wl_surface_set_input_region(video_surface_, empty);
    wl_region_destroy(empty);
    {
        const ShmBuffer b = create_shm_buffer(shm_, 1, 1);
        munmap(b.data, b.size);
        video_buffer_ = b.buffer;
    }
    wl_surface_attach(video_surface_, video_buffer_, 0, 0);
    wl_surface_commit(video_surface_);

    overlay_surface_    = wl_compositor_create_surface(compositor_);
    overlay_subsurface_ = wl_subcompositor_get_subsurface(subcompositor_, overlay_surface_,
                                                          surface_);
    wl_subsurface_set_desync(overlay_subsurface_);

    decor_ = libdecor_new(display_, &Listeners::decor);
    if (!decor_)
        throw std::runtime_error("libdecor_new failed");
    frame_ = libdecor_decorate(decor_, surface_, &Listeners::frame, this);
    if (!frame_)
        throw std::runtime_error("libdecor_decorate failed");

    libdecor_frame_set_title(frame_, title.c_str());
    libdecor_frame_set_app_id(frame_, "player");
    libdecor_frame_set_min_content_size(frame_, 160, 90);
    libdecor_frame_map(frame_);

    // Wait for the first configure, which attaches our first buffer.
    while (!configured_) {
        if (libdecor_dispatch(decor_, -1) < 0)
            throw std::runtime_error("Wayland dispatch failed before window was configured");
    }
}

Window::~Window()
{
    if (frame_)      libdecor_frame_unref(frame_);
    if (decor_)      libdecor_unref(decor_);
    if (buffer_)     wl_buffer_destroy(buffer_);
    if (keyboard_)   release_keyboard(keyboard_);
    if (pointer_)    release_pointer(pointer_);
    if (cursor_surface_)     wl_surface_destroy(cursor_surface_);
    if (cursor_theme_)       wl_cursor_theme_destroy(cursor_theme_);
    if (overlay_subsurface_) wl_subsurface_destroy(overlay_subsurface_);
    if (overlay_surface_)    wl_surface_destroy(overlay_surface_);
    if (video_subsurface_)   wl_subsurface_destroy(video_subsurface_);
    if (video_surface_)      wl_surface_destroy(video_surface_);
    if (video_buffer_)       wl_buffer_destroy(video_buffer_);
    if (surface_)    wl_surface_destroy(surface_);
    if (subcompositor_) wl_subcompositor_destroy(subcompositor_);
    if (seat_) {
        if (wl_seat_get_version(seat_) >= WL_SEAT_RELEASE_SINCE_VERSION) wl_seat_release(seat_);
        else wl_seat_destroy(seat_);
    }
    if (shm_)        wl_shm_destroy(shm_);
    if (compositor_) wl_compositor_destroy(compositor_);
    if (registry_)   wl_registry_destroy(registry_);
    if (display_) {
        wl_display_flush(display_);
        wl_display_disconnect(display_);
    }
}

void Window::toggle_fullscreen()
{
    if (fullscreen_)
        libdecor_frame_unset_fullscreen(frame_);
    else
        libdecor_frame_set_fullscreen(frame_, nullptr);
}

void Window::configure(libdecor_configuration* config)
{
    int w = 0;
    int h = 0;
    // No size from the compositor (e.g. first configure) => keep our own.
    if (!libdecor_configuration_get_content_size(config, frame_, &w, &h) || w <= 0 || h <= 0) {
        w = width_;
        h = height_;
    }
    width_  = w;
    height_ = h;

    libdecor_window_state state = LIBDECOR_WINDOW_STATE_NONE;
    if (libdecor_configuration_get_window_state(config, &state))
        fullscreen_ = state & LIBDECOR_WINDOW_STATE_FULLSCREEN;

    libdecor_state* s = libdecor_state_new(width_, height_);
    libdecor_frame_commit(frame_, s, config);
    libdecor_state_free(s);

    if (width_ != buffer_width_ || height_ != buffer_height_) {
        redraw_background();
        place_overlay();
        if (on_resize_)
            on_resize_(width_, height_);
    }
    wl_surface_commit(surface_);
    configured_ = true;
}

void Window::redraw_background()
{
    const int stride = width_ * 4;
    const int size   = stride * height_;

    const int fd = memfd_create("player-bg", MFD_CLOEXEC);
    if (fd < 0 || ftruncate(fd, size) < 0) {
        if (fd >= 0) ::close(fd);
        throw std::runtime_error("cannot allocate shm buffer");
    }
    // A freshly truncated memfd is zero-filled == opaque black in XRGB8888.

    wl_shm_pool* pool = wl_shm_create_pool(shm_, fd, size);
    wl_buffer* buffer = wl_shm_pool_create_buffer(pool, 0, width_, height_, stride,
                                                  WL_SHM_FORMAT_XRGB8888);
    wl_shm_pool_destroy(pool);
    ::close(fd);

    wl_surface_attach(surface_, buffer, 0, 0);
    wl_surface_damage(surface_, 0, 0, width_, height_);

    if (buffer_)
        wl_buffer_destroy(buffer_);
    buffer_        = buffer;
    buffer_width_  = width_;
    buffer_height_ = height_;
}

void Window::place_overlay()
{
    const int y = height_ - overlay_height_;
    if (y == overlay_y_)
        return;
    wl_subsurface_set_position(overlay_subsurface_, 0, y);
    overlay_y_ = y;
}

void Window::show_overlay(int height, const PaintFn& paint)
{
    if (height != overlay_height_) {
        overlay_height_ = height;
        place_overlay();
        wl_surface_commit(surface_); // applies the subsurface position
    }

    auto* b = new ShmBuffer{create_shm_buffer(shm_, width_, height)};
    wl_buffer_add_listener(b->buffer, &overlay_buffer_listener, b);
    paint(static_cast<std::uint8_t*>(b->data), width_, height, width_ * 4);

    wl_surface_attach(overlay_surface_, b->buffer, 0, 0);
    wl_surface_damage_buffer(overlay_surface_, 0, 0, width_, height);
    wl_surface_commit(overlay_surface_);
    overlay_visible_ = true;
}

void Window::hide_overlay()
{
    if (!overlay_visible_)
        return;
    wl_surface_attach(overlay_surface_, nullptr, 0, 0);
    wl_surface_commit(overlay_surface_);
    overlay_visible_ = false;
}

void Window::pointer_event(PointerEvent::Type type, double x, double y, std::uint32_t button)
{
    if (pointer_focus_ == overlay_surface_)
        y += overlay_y_;
    pointer_x_ = x;
    pointer_y_ = y;
    if (on_pointer_)
        on_pointer_({.type = type, .x = x, .y = y, .button = button, .scroll = 0});
}

// Without it the compositor may show no cursor.
void Window::set_cursor(std::uint32_t serial)
{
    if (!cursor_theme_) {
        const char* size_env = std::getenv("XCURSOR_SIZE");
        int size = size_env ? std::atoi(size_env) : 0;
        if (size <= 0)
            size = 24;
        cursor_theme_ = wl_cursor_theme_load(std::getenv("XCURSOR_THEME"), size, shm_);
        if (!cursor_theme_)
            return;
        cursor_surface_ = wl_compositor_create_surface(compositor_);
    }
    wl_cursor* cursor = wl_cursor_theme_get_cursor(cursor_theme_, "default");
    if (!cursor)
        cursor = wl_cursor_theme_get_cursor(cursor_theme_, "left_ptr");
    if (!cursor || cursor->image_count == 0)
        return;
    wl_cursor_image* image = cursor->images[0];
    wl_pointer_set_cursor(pointer_, serial, cursor_surface_,
                          static_cast<std::int32_t>(image->hotspot_x),
                          static_cast<std::int32_t>(image->hotspot_y));
    wl_surface_attach(cursor_surface_, wl_cursor_image_get_buffer(image), 0, 0);
    wl_surface_damage(cursor_surface_, 0, 0, static_cast<std::int32_t>(image->width),
                      static_cast<std::int32_t>(image->height));
    wl_surface_commit(cursor_surface_);
}

int  Window::fd() const              { return wl_display_get_fd(display_); }
bool Window::prepare_read()          { return wl_display_prepare_read(display_) == 0; }
void Window::read_events()           { wl_display_read_events(display_); }
void Window::cancel_read()           { wl_display_cancel_read(display_); }
void Window::dispatch_pending()      { wl_display_dispatch_pending(display_); }
void Window::flush()                 { wl_display_flush(display_); }
void Window::dispatch_decorations()  { libdecor_dispatch(decor_, 0); }

} // namespace player
