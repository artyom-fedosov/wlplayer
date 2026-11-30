module;

#include <gst/audio/streamvolume.h>
#include <gst/gst.h>
#include <gst/video/videooverlay.h>
#include <gst/wayland/wayland.h>

export module gst;

import std;
import media;

namespace player {

struct GstObjectDeleter {
    void operator()(void* p) const { gst_object_unref(p); }
};
template <typename T>
using GstPtr = std::unique_ptr<T, GstObjectDeleter>;

struct GErrorDeleter {
    void operator()(GError* e) const { g_error_free(e); }
};
struct GFreeDeleter {
    void operator()(void* p) const { g_free(p); }
};

} // namespace player

export namespace player {

class Player {
public:
    Player(const Media& media, wl_display* display, wl_surface* surface,
           int width, int height);
    ~Player();

    Player(const Player&)            = delete;
    Player& operator=(const Player&) = delete;

    void play();
    void toggle_pause();
    void resize(int width, int height);

    void seek_by(double seconds);
    void seek_to_fraction(double fraction);

    // Ranged pipelines only.
    void switch_video(const std::string& uri);

    // Cubic (perceptual) scale, 0..1.
    void   set_volume(double volume);
    double volume() const { return volume_level_; }
    void   set_muted(bool muted);
    bool   muted() const { return muted_; }

    bool                  paused() const { return paused_; }
    std::optional<double> position() const; // seconds
    std::optional<double> duration() const;

    int  bus_fd() const;
    void handle_bus();
    bool finished() const { return finished_; }
    bool failed() const { return failed_; }

private:
    static GstBusSyncReply sync_handler(GstBus*, GstMessage*, void* self);
    static void pad_added(GstElement*, GstPad* pad, void* self);

    GstElement* make(const char* factory, const char* name = nullptr);
    void build_playbin(GstElement* video_sink);
    void build_ranged(GstElement* video_sink);
    GstElement* add_stream(const std::string& uri, std::array<GstElement*, 3>& chain);
    void finish_switch();
    void seek_to(std::int64_t position); // ns
    void update_state();

    Media              media_;

    GstPtr<GstElement> pipeline_;
    GstPtr<GstBus>     bus_;
    wl_display*        display_;
    wl_surface*        surface_;

    GstElement* video_in_ = nullptr;
    GstElement* audio_in_ = nullptr;
    GstStreamVolume* volume_ = nullptr;
    // Cached: PulseAudio applies volume/mute asynchronously.
    double volume_level_ = 1;
    bool   muted_        = false;
    std::array<GstElement*, 3> video_chain_{}; // source, queue2, decodebin

    enum class Switch { none, linking, seeking };
    std::atomic<Switch> switch_{Switch::none};
    std::int64_t              switch_position_ = 0;
    GstElement*         video_sink_      = nullptr;

    std::mutex       mutex_;      // guards overlay_ and size
    GstVideoOverlay* overlay_ = nullptr;
    int              width_;
    int              height_;

    std::map<GstObject*, int> buffering_; // percent per queue2
    bool paused_   = false;
    bool finished_ = false;
    bool failed_   = false;
};

} // namespace player
