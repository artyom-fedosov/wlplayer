export module controls;

import std;

export namespace player {

class Controls {
public:
    static constexpr int strip_height = 64;

    enum class Part { none, bar, play, mute, volume, quality, menu_item };
    struct Hit {
        Part        part  = Part::none;
        std::size_t index = 0;
        bool operator==(const Hit&) const = default;
    };

    int height() const;

    Hit hit_at(double x, double y, int width) const; // y from the overlay's top
    double fraction_at(double x, int width) const;
    static double volume_at(double x);

    // Setters return true when the drawing changes.
    bool set_time(double position, double duration); // duration <= 0: unknown
    bool set_paused(bool paused);
    bool set_hover(Hit hit);
    bool set_drag(std::optional<double> fraction);
    bool set_qualities(std::vector<std::string> labels, std::size_t current);
    bool set_quality(std::size_t index);
    bool set_menu_open(bool open);
    bool set_volume(double volume, bool muted);

    bool                  paused() const { return paused_; }
    std::optional<double> drag() const { return drag_; }
    bool                  menu_open() const { return menu_open_; }

    // Premultiplied ARGB8888, height() rows.
    void paint(std::uint8_t* pixels, int width, int stride) const;

private:
    double                   position_ = 0;
    double                   duration_ = 0;
    bool                     paused_   = false;
    Hit                      hover_;
    std::optional<double>    drag_;
    std::vector<std::string> qualities_;
    std::size_t              quality_   = 0;
    bool                     menu_open_ = false;
    double                   volume_    = 1;
    bool                     muted_     = false;
};

} // namespace player
