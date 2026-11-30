module;

#include <cairo.h>

module controls;

import std;

namespace player {

namespace {

// y values are from the strip's top (below the menu, when open).
constexpr double margin      = 12;
constexpr double bar_y       = 22;
constexpr double bar_width   = 4;
constexpr double bar_hover   = 6;
constexpr double knob_radius = 7;
constexpr double button_y    = 46;
constexpr double play_x      = 28;
constexpr double speaker_x   = 64;
constexpr double slider_x0   = 84;
constexpr double slider_x1   = 148;
constexpr double text_x      = 164;
constexpr double text_size   = 13;
constexpr double quality_w   = 120;
constexpr double quality_h   = 26;

constexpr double menu_w    = 180;
constexpr double menu_pad  = 6;
constexpr double item_h    = 28;
constexpr double menu_gap  = 4;

// Larger than drawn, so the thin bar is easy to hit.
constexpr double bar_hit_top    = 8;
constexpr double bar_hit_bottom = 34;
constexpr double play_hit       = 20;

std::string format_time(double seconds)
{
    const long s = std::lround(std::max(seconds, 0.0));
    return s >= 3600 ? std::format("{}:{:02}:{:02}", s / 3600, s / 60 % 60, s % 60)
                     : std::format("{}:{:02}", s / 60, s % 60);
}

void rounded_rect(cairo_t* cr, double x, double y, double w, double h, double r)
{
    const double pi = std::numbers::pi;
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -pi / 2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, pi / 2);
    cairo_arc(cr, x + r, y + h - r, r, pi / 2, pi);
    cairo_arc(cr, x + r, y + r, r, pi, 3 * pi / 2);
    cairo_close_path(cr);
}

void draw_text(cairo_t* cr, const std::string& text, double x, double y, bool centre = false,
               bool bold = false)
{
    cairo_select_font_face(cr, "sans-serif", CAIRO_FONT_SLANT_NORMAL,
                           bold ? CAIRO_FONT_WEIGHT_BOLD : CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, text_size);
    cairo_text_extents_t ext;
    cairo_text_extents(cr, text.c_str(), &ext);
    const double left = centre ? x - ext.width / 2 - ext.x_bearing : x;
    cairo_move_to(cr, left, y + text_size * 0.35);
    cairo_show_text(cr, text.c_str());
}

} // namespace

int Controls::height() const
{
    if (!menu_open_ || qualities_.empty())
        return strip_height;
    return strip_height + static_cast<int>(qualities_.size() * item_h + 2 * menu_pad + menu_gap);
}

Controls::Hit Controls::hit_at(double x, double y, int width) const
{
    const double strip = height() - strip_height;

    if (menu_open_ && y < strip) {
        const double left = width - margin - menu_w;
        const double row  = (y - menu_pad) / item_h;
        if (x >= left && x <= width - margin && row >= 0 && row < static_cast<double>(qualities_.size()))
            return {Part::menu_item, static_cast<std::size_t>(row)};
        return {};
    }

    y -= strip;
    if (y >= bar_hit_top && y < bar_hit_bottom && x >= margin - knob_radius
        && x <= width - margin + knob_radius)
        return {Part::bar};
    if (std::abs(x - play_x) <= play_hit && std::abs(y - button_y) <= play_hit)
        return {Part::play};
    if (std::abs(y - button_y) <= play_hit) {
        if (std::abs(x - speaker_x) <= 14)
            return {Part::mute};
        if (x >= slider_x0 - knob_radius && x <= slider_x1 + knob_radius)
            return {Part::volume};
    }
    if (!qualities_.empty() && x >= width - margin - quality_w && x <= width - margin
        && std::abs(y - button_y) <= play_hit)
        return {Part::quality};
    return {};
}

double Controls::fraction_at(double x, int width) const
{
    const double length = std::max(width - 2 * margin, 1.0);
    return std::clamp((x - margin) / length, 0.0, 1.0);
}

double Controls::volume_at(double x)
{
    return std::clamp((x - slider_x0) / (slider_x1 - slider_x0), 0.0, 1.0);
}

bool Controls::set_volume(double volume, bool muted)
{
    if (volume == volume_ && muted == muted_)
        return false;
    volume_ = volume;
    muted_  = muted;
    return true;
}

bool Controls::set_time(double position, double duration)
{
    if (position == position_ && duration == duration_)
        return false;
    position_ = position;
    duration_ = duration;
    return true;
}

bool Controls::set_paused(bool paused)  { return std::exchange(paused_, paused) != paused; }
bool Controls::set_hover(Hit hit)       { return std::exchange(hover_, hit) != hit; }
bool Controls::set_menu_open(bool open) { return std::exchange(menu_open_, open) != open; }
bool Controls::set_drag(std::optional<double> fraction)
{
    return std::exchange(drag_, fraction) != fraction;
}

bool Controls::set_qualities(std::vector<std::string> labels, std::size_t current)
{
    qualities_ = std::move(labels);
    quality_   = current;
    return true;
}

bool Controls::set_quality(std::size_t index) { return std::exchange(quality_, index) != index; }

void Controls::paint(std::uint8_t* pixels, int width, int stride) const
{
    const int total = height();
    cairo_surface_t* surface =
        cairo_image_surface_create_for_data(pixels, CAIRO_FORMAT_ARGB32, width, total, stride);
    cairo_t* cr = cairo_create(surface);
    const double strip = total - strip_height;

    if (menu_open_ && !qualities_.empty()) {
        const double left = width - margin - menu_w;
        rounded_rect(cr, left, 0, menu_w, strip - menu_gap, 8);
        cairo_set_source_rgba(cr, 0.11, 0.11, 0.11, 0.92);
        cairo_fill(cr);
        for (std::size_t i = 0; i < qualities_.size(); ++i) {
            const double top = menu_pad + i * item_h;
            if (hover_ == Hit{Part::menu_item, i}) {
                cairo_set_source_rgba(cr, 1, 1, 1, 0.12);
                cairo_rectangle(cr, left, top, menu_w, item_h);
                cairo_fill(cr);
            }
            const bool current = i == quality_;
            if (current) {
                cairo_set_source_rgb(cr, 1, 0, 0.2);
                cairo_arc(cr, left + 16, top + item_h / 2, 4, 0, 2 * std::numbers::pi);
                cairo_fill(cr);
            }
            cairo_set_source_rgb(cr, 1, 1, 1);
            draw_text(cr, qualities_[i], left + 30, top + item_h / 2, false, current);
        }
    }

    cairo_translate(cr, 0, strip);

    // Keeps white controls readable on bright video.
    cairo_pattern_t* shade = cairo_pattern_create_linear(0, 0, 0, strip_height);
    cairo_pattern_add_color_stop_rgba(shade, 0, 0, 0, 0, 0);
    cairo_pattern_add_color_stop_rgba(shade, 1, 0, 0, 0, 0.7);
    cairo_set_source(cr, shade);
    cairo_rectangle(cr, 0, 0, width, strip_height);
    cairo_fill(cr);
    cairo_pattern_destroy(shade);

    const double fraction = drag_ ? *drag_ : duration_ > 0 ? std::clamp(position_ / duration_, 0.0, 1.0) : 0.0;
    const bool   active   = drag_ || hover_.part == Part::bar;
    const double x0 = margin;
    const double x1 = width - margin;
    const double xf = x0 + fraction * (x1 - x0);

    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_width(cr, active ? bar_hover : bar_width);
    cairo_set_source_rgba(cr, 1, 1, 1, 0.35);
    cairo_move_to(cr, x0, bar_y);
    cairo_line_to(cr, x1, bar_y);
    cairo_stroke(cr);

    cairo_set_source_rgb(cr, 1, 0, 0.2);
    if (fraction > 0) {
        cairo_move_to(cr, x0, bar_y);
        cairo_line_to(cr, xf, bar_y);
        cairo_stroke(cr);
    }
    if (active) {
        cairo_arc(cr, xf, bar_y, knob_radius, 0, 2 * std::numbers::pi);
        cairo_fill(cr);
    }

    if (hover_.part == Part::play) {
        cairo_set_source_rgba(cr, 1, 1, 1, 0.15);
        cairo_arc(cr, play_x, button_y, 16, 0, 2 * std::numbers::pi);
        cairo_fill(cr);
    }
    cairo_set_source_rgb(cr, 1, 1, 1);
    if (paused_) {
        cairo_move_to(cr, play_x - 5, button_y - 8);
        cairo_line_to(cr, play_x + 8, button_y);
        cairo_line_to(cr, play_x - 5, button_y + 8);
        cairo_close_path(cr);
    } else {
        cairo_rectangle(cr, play_x - 7, button_y - 8, 5, 16);
        cairo_rectangle(cr, play_x + 2, button_y - 8, 5, 16);
    }
    cairo_fill(cr);

    if (hover_.part == Part::mute) {
        cairo_set_source_rgba(cr, 1, 1, 1, 0.15);
        cairo_arc(cr, speaker_x, button_y, 16, 0, 2 * std::numbers::pi);
        cairo_fill(cr);
    }
    cairo_set_source_rgb(cr, 1, 1, 1);
    const double sx = speaker_x - 6;
    cairo_move_to(cr, sx - 3, button_y - 3);
    cairo_line_to(cr, sx + 1, button_y - 3);
    cairo_line_to(cr, sx + 6, button_y - 8);
    cairo_line_to(cr, sx + 6, button_y + 8);
    cairo_line_to(cr, sx + 1, button_y + 3);
    cairo_line_to(cr, sx - 3, button_y + 3);
    cairo_close_path(cr);
    cairo_fill(cr);
    cairo_set_line_width(cr, 1.8);
    if (muted_ || volume_ == 0) {
        cairo_move_to(cr, sx + 10, button_y - 4);
        cairo_line_to(cr, sx + 18, button_y + 4);
        cairo_move_to(cr, sx + 18, button_y - 4);
        cairo_line_to(cr, sx + 10, button_y + 4);
        cairo_stroke(cr);
    } else {
        const double pi = std::numbers::pi;
        cairo_arc(cr, sx + 6, button_y, 5, -pi / 4, pi / 4);
        cairo_stroke(cr);
        if (volume_ > 0.5) {
            cairo_arc(cr, sx + 6, button_y, 9, -pi / 3, pi / 3);
            cairo_stroke(cr);
        }
    }

    const double level = muted_ ? 0.0 : volume_;
    const double xv    = slider_x0 + level * (slider_x1 - slider_x0);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_width(cr, bar_width);
    cairo_set_source_rgba(cr, 1, 1, 1, 0.35);
    cairo_move_to(cr, slider_x0, button_y);
    cairo_line_to(cr, slider_x1, button_y);
    cairo_stroke(cr);
    cairo_set_source_rgb(cr, 1, 1, 1);
    if (level > 0) {
        cairo_move_to(cr, slider_x0, button_y);
        cairo_line_to(cr, xv, button_y);
        cairo_stroke(cr);
    }
    cairo_arc(cr, xv, button_y, hover_.part == Part::volume ? 6 : 4.5, 0, 2 * std::numbers::pi);
    cairo_fill(cr);

    if (duration_ > 0) {
        const double shown = drag_ ? *drag_ * duration_ : position_;
        draw_text(cr, format_time(shown) + " / " + format_time(duration_), text_x, button_y);
    }

    if (!qualities_.empty()) {
        const double left = width - margin - quality_w;
        if (hover_.part == Part::quality || menu_open_) {
            rounded_rect(cr, left, button_y - quality_h / 2, quality_w, quality_h, 6);
            cairo_set_source_rgba(cr, 1, 1, 1, 0.15);
            cairo_fill(cr);
        }
        cairo_set_source_rgb(cr, 1, 1, 1);
        draw_text(cr, qualities_[quality_], left + quality_w / 2 - 6, button_y, true);
        const double cx = left + quality_w - 16, dy = menu_open_ ? 2.5 : -2.5;
        cairo_set_line_width(cr, 1.8);
        cairo_move_to(cr, cx - 4, button_y - dy);
        cairo_line_to(cr, cx, button_y + dy);
        cairo_line_to(cr, cx + 4, button_y - dy);
        cairo_stroke(cr);
    }

    cairo_destroy(cr);
    cairo_surface_flush(surface);
    cairo_surface_destroy(surface);
}

} // namespace player
