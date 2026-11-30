// C headers stay #included: `import std;` does not export macros like errno/EINTR.
#include <errno.h>
#include <poll.h>
#include <sys/timerfd.h>
#include <unistd.h>

import std;

import controls;
import wayland;
import gst;
import media;

namespace {

using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

class Ui {
public:
    Ui(player::Window& window, player::Player& player, const player::Media& media);

    void pointer(const player::PointerEvent& e);
    void repaint() { dirty_ = true; }
    void update();
    void change_volume(double delta);
    void toggle_mute();

private:
    using Type = player::PointerEvent::Type;
    using Part = player::Controls::Part;
    using Hit  = player::Controls::Hit;

    double overlay_top() const { return window_.height() - controls_.height(); }
    void   press(const Hit& hit, bool in_overlay, double x);
    void   seek(double fraction);
    void   select_quality(std::size_t index);
    void   set_volume(double volume);

    player::Window&              window_;
    player::Player&              player_;
    std::vector<player::Quality> qualities_;
    player::Controls             controls_;
    Clock::time_point last_motion_ = Clock::now(); // shown at start
    Clock::time_point hold_until_;   // after a seek, show its target
    bool              dragging_volume_ = false;
    bool              over_overlay_ = false;
    bool              dirty_        = true;
};

Ui::Ui(player::Window& window, player::Player& player, const player::Media& media)
    : window_{window}, player_{player}, qualities_{media.qualities}
{
    std::vector<std::string> labels;
    for (const auto& q : qualities_)
        labels.push_back(q.label);
    controls_.set_qualities(std::move(labels), media.quality);
}

void Ui::pointer(const player::PointerEvent& e)
{
    const int  width = window_.width();
    const bool in_overlay = e.type != Type::leave && e.y >= overlay_top();
    const Hit  hit = in_overlay ? controls_.hit_at(e.x, e.y - overlay_top(), width) : Hit{};

    switch (e.type) {
    case Type::enter:
    case Type::motion:
        last_motion_  = Clock::now();
        over_overlay_ = in_overlay;
        dirty_ |= controls_.set_hover(hit);
        if (controls_.drag())
            dirty_ |= controls_.set_drag(controls_.fraction_at(e.x, width));
        if (dragging_volume_)
            set_volume(player::Controls::volume_at(e.x));
        break;
    case Type::scroll:
        last_motion_ = Clock::now();
        change_volume(-e.scroll * 0.05);
        break;
    case Type::leave:
        over_overlay_ = false;
        dirty_ |= controls_.set_hover({});
        break;
    case Type::press:
        if (e.button == player::button::left)
            press(hit, in_overlay, e.x);
        break;
    case Type::release:
        dragging_volume_ = false;
        if (e.button == player::button::left && controls_.drag()) {
            seek(*controls_.drag());
            dirty_ |= controls_.set_drag(std::nullopt);
        }
        break;
    }
}

void Ui::press(const Hit& hit, bool in_overlay, double x)
{
    if (controls_.menu_open()) {
        if (hit.part == Part::menu_item)
            select_quality(hit.index);
        dirty_ |= controls_.set_menu_open(false);
        dirty_ |= controls_.set_hover({});
        return;
    }
    switch (hit.part) {
    case Part::bar:       dirty_ |= controls_.set_drag(controls_.fraction_at(x, window_.width())); break;
    case Part::play:      player_.toggle_pause(); break;
    case Part::mute:      toggle_mute(); break;
    case Part::volume:
        dragging_volume_ = true;
        set_volume(player::Controls::volume_at(x));
        break;
    case Part::quality:   dirty_ |= controls_.set_menu_open(true); break;
    case Part::menu_item: break;
    case Part::none:
        if (!in_overlay)
            player_.toggle_pause();
        break;
    }
}

void Ui::select_quality(std::size_t index)
{
    if (index >= qualities_.size() || !controls_.set_quality(index))
        return;
    std::cerr << "Quality " << qualities_[index].label << '\n';
    player_.switch_video(qualities_[index].uri);
    dirty_ = true;
}

void Ui::set_volume(double volume)
{
    player_.set_volume(volume);
    if (player_.muted() && volume > 0)
        player_.set_muted(false);
}

void Ui::change_volume(double delta)
{
    set_volume(std::clamp(player_.volume() + delta, 0.0, 1.0));
    std::cerr << "Volume " << std::lround(player_.volume() * 100) << "%\n";
}

void Ui::toggle_mute()
{
    player_.set_muted(!player_.muted());
    std::cerr << (player_.muted() ? "Muted" : "Unmuted") << '\n';
}

void Ui::seek(double fraction)
{
    player_.seek_to_fraction(fraction);
    if (const auto duration = player_.duration()) {
        controls_.set_time(fraction * *duration, *duration);
        hold_until_ = Clock::now() + 1s;
    }
}

void Ui::update()
{
    const auto now = Clock::now();
    if (now >= hold_until_)
        dirty_ |= controls_.set_time(player_.position().value_or(0), player_.duration().value_or(0));
    dirty_ |= controls_.set_paused(player_.paused());
    dirty_ |= controls_.set_volume(player_.volume(), player_.muted());

    const bool visible = controls_.paused() || controls_.drag() || controls_.menu_open()
                         || dragging_volume_
                         || over_overlay_ || now - last_motion_ < 3s;
    if (!visible) {
        window_.hide_overlay();
        return;
    }
    if (dirty_ || !window_.overlay_visible()) {
        window_.show_overlay(controls_.height(),
                             [this](std::uint8_t* pixels, int width, int, int stride) {
                                 controls_.paint(pixels, width, stride);
                             });
        dirty_ = false;
    }
}

} // namespace

int main(int argc, char** argv)
{
    player::YtdlpArgs ytdlp_args;
    const char*       location = nullptr;
    bool              usage    = false;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg{argv[i]};
        if ((arg == "--cookies-from-browser" || arg == "--cookies") && i + 1 < argc) {
            ytdlp_args.emplace_back(arg);
            ytdlp_args.emplace_back(argv[++i]);
        } else if (!arg.starts_with("--") && !location) {
            location = argv[i];
        } else {
            usage = true;
        }
    }
    if (usage || !location) {
        std::cerr << "usage: " << argv[0] << " [options] <file-uri-or-youtube-url>\n"
                  << "options (YouTube, when it asks to sign in; passed to yt-dlp):\n"
                  << "  --cookies-from-browser BROWSER  use the browser's cookies (firefox,\n"
                  << "                                  chrome, chromium, brave, edge, ...)\n"
                  << "  --cookies FILE                  use cookies from a cookies.txt file\n"
                  << "mouse: click/drag the bar = seek, click the video or button = pause/play,\n"
                  << "       speaker = mute, its slider or the wheel = volume,\n"
                  << "       quality button (bottom right, YouTube) = choose the video quality\n"
                  << "keys: Space = pause/play, F = fullscreen, Q/Esc = quit\n"
                  << "      Left/Right = -/+10 s, Down/Up = -/+1 min, Home/End = start/end,\n"
                  << "      0..9 = jump to 0%..90%, -/+ = volume, M = mute\n";
        return 2;
    }

    try {
        const player::Media media = player::resolve_media(location, ytdlp_args);
        player::Window window{media.title.empty() ? "Player" : media.title};
        player::Player player{media, window.display(), window.video_surface(),
                              window.width(), window.height()};
        Ui ui{window, player, media};

        window.on_resize([&](int w, int h) {
            player.resize(w, h);
            ui.repaint();
        });
        window.on_pointer([&](const player::PointerEvent& e) { ui.pointer(e); });
        window.on_key([&](std::uint32_t key) {
            switch (key) {
            case player::key::space: player.toggle_pause(); break;
            case player::key::f:     window.toggle_fullscreen(); break;
            case player::key::left:  player.seek_by(-10); break;
            case player::key::right: player.seek_by(+10); break;
            case player::key::down:  player.seek_by(-60); break;
            case player::key::up:    player.seek_by(+60); break;
            case player::key::home:  player.seek_to_fraction(0.0); break;
            case player::key::end:   player.seek_to_fraction(1.0); break;
            case player::key::minus:
            case player::key::kp_minus: ui.change_volume(-0.05); break;
            case player::key::equal:
            case player::key::kp_plus:  ui.change_volume(+0.05); break;
            case player::key::m:        ui.toggle_mute(); break;
            case player::key::q:
            case player::key::esc:   window.close(); break;
            default:
                if (key >= player::key::digit_1 && key <= player::key::digit_0) // 1..9, 0
                    player.seek_to_fraction((key - player::key::digit_1 + 1) % 10 / 10.0);
                break;
            }
        });

        player.play();

        const int timer = timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC | TFD_NONBLOCK);
        if (timer < 0)
            throw std::runtime_error("timerfd_create failed");
        const itimerspec period{.it_interval = {.tv_sec = 0, .tv_nsec = 250'000'000},
                                .it_value    = {.tv_sec = 0, .tv_nsec = 250'000'000}};
        timerfd_settime(timer, 0, &period, nullptr);
        struct TimerCloser { int fd; ~TimerCloser() { ::close(fd); } } timer_closer{timer};

        std::array<pollfd, 3> fds{{
            {.fd = window.fd(), .events = POLLIN, .revents = 0},
            {.fd = player.bus_fd(), .events = POLLIN, .revents = 0},
            {.fd = timer, .events = POLLIN, .revents = 0},
        }};

        while (window.running() && !player.finished()) {
            // Standard libwayland pattern: drain queued events before blocking.
            while (!window.prepare_read())
                window.dispatch_pending();
            window.flush();

            if (poll(fds.data(), fds.size(), -1) < 0 && errno != EINTR) {
                window.cancel_read();
                throw std::runtime_error("poll failed");
            }

            if (fds[0].revents & POLLIN)
                window.read_events();
            else
                window.cancel_read();
            window.dispatch_pending();
            window.dispatch_decorations(); // libdecor plugin work (e.g. GTK title bar)

            if (fds[0].revents & (POLLERR | POLLHUP))
                throw std::runtime_error("Wayland connection lost");

            if (fds[1].revents & POLLIN)
                player.handle_bus();

            if (fds[2].revents & POLLIN) {
                std::uint64_t expirations = 0;
                [[maybe_unused]] auto n = ::read(timer, &expirations, sizeof expirations);
            }
            ui.update();
        }

        return player.failed() ? 1 : 0;
    } catch (const std::exception& e) {
        std::cerr << "player: " << e.what() << '\n';
        return 1;
    }
}
