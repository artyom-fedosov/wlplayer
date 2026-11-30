module;

#include <gst/audio/streamvolume.h>
#include <gst/gst.h>
#include <gst/video/videooverlay.h>
#include <gst/wayland/wayland.h>

module gst;

import std;
import httpsrc;

namespace player {

Player::Player(const Media& media, wl_display* display, wl_surface* surface,
               int width, int height)
    : media_{media}, display_{display}, surface_{surface}, width_{width}, height_{height}
{
    gst_init(nullptr, nullptr);

    GstElement* sink = gst_element_factory_make("waylandsink", "videosink");
    if (!sink)
        throw std::runtime_error("missing GStreamer element 'waylandsink'");
    gst_object_ref_sink(sink);
    GstPtr<GstElement> video_sink{sink};

    if (media_.ranged)
        build_ranged(video_sink.get());
    else
        build_playbin(video_sink.get());

    // Share our wl_display, so waylandsink does not open its own.
    GstContext* ctx = gst_wl_display_handle_context_new(display_);
    gst_element_set_context(pipeline_.get(), ctx);
    gst_context_unref(ctx);

    bus_.reset(gst_element_get_bus(pipeline_.get()));
    gst_bus_set_sync_handler(bus_.get(), &Player::sync_handler, this, nullptr);
}

GstElement* Player::make(const char* factory, const char* name)
{
    GstElement* e = gst_element_factory_make(factory, name);
    if (!e)
        throw std::runtime_error(std::string{"missing GStreamer element '"} + factory + "'");
    return e;
}

void Player::build_playbin(GstElement* video_sink)
{
    pipeline_.reset(GST_ELEMENT(gst_object_ref_sink(make("playbin", "player"))));
    g_object_set(pipeline_.get(), "uri", media_.main.uri.c_str(), "video-sink", video_sink,
                 nullptr);
    volume_ = GST_STREAM_VOLUME(pipeline_.get());
}

void Player::build_ranged(GstElement* video_sink)
{
    pipeline_.reset(GST_ELEMENT(gst_object_ref_sink(gst_pipeline_new("player"))));
    GstBin* bin = GST_BIN(pipeline_.get());

    add_stream(media_.main.uri, video_chain_);
    if (media_.audio) {
        std::array<GstElement*, 3> audio_chain{};
        add_stream(media_.audio->uri, audio_chain);
    }

    GstElement* vconv = make("videoconvert");
    gst_bin_add_many(bin, vconv, video_sink, nullptr); // bin adds its own ref
    GstElement* aconv = make("audioconvert");
    GstElement* vol   = make("volume");
    GstElement* ares  = make("audioresample");
    GstElement* asink = make("autoaudiosink");
    gst_bin_add_many(bin, aconv, vol, ares, asink, nullptr);
    volume_ = GST_STREAM_VOLUME(vol);

    if (!gst_element_link(vconv, video_sink)
        || !gst_element_link_many(aconv, vol, ares, asink, nullptr))
        throw std::runtime_error("cannot link the playback pipeline");
    video_in_   = vconv;
    audio_in_   = aconv;
    video_sink_ = video_sink;
}

GstElement* Player::add_stream(const std::string& uri, std::array<GstElement*, 3>& chain)
{
    GstBin*     bin    = GST_BIN(pipeline_.get());
    GstElement* src    = make_range_http_src(uri);
    GstElement* queue  = make("queue2");
    GstElement* decode = make("decodebin");
    gst_bin_add_many(bin, src, queue, decode, nullptr);
    // In bytes: before playback starts, queue2 cannot estimate time.
    g_object_set(queue, "use-buffering", true, "max-size-bytes", 16u << 20,
                 "max-size-time", std::uint64_t{0}, "max-size-buffers", 0u,
                 "high-watermark", 0.1, nullptr);
    if (!gst_element_link_many(src, queue, decode, nullptr))
        throw std::runtime_error("cannot link the stream source");
    g_signal_connect(decode, "pad-added", G_CALLBACK(&Player::pad_added), this);
    chain = {src, queue, decode};
    return src;
}

// The new stream starts at 0: once pad_added has linked it, handle_bus seeks
// back to the old position.
void Player::switch_video(const std::string& uri)
{
    if (!media_.ranged || !video_chain_[0])
        return;
    std::int64_t position = 0;
    if (switch_ == Switch::none)
        switch_position_ =
            gst_element_query_position(pipeline_.get(), GST_FORMAT_TIME, &position) ? position : 0;
    switch_ = Switch::linking;
    update_state();

    g_object_set(video_sink_, "show-preroll-frame", false, nullptr);

    // The old stream's thread may be blocked in the paused sink: a flush
    // releases it. It must end before the seek, which the sink would refuse.
    GstPtr<GstPad> video_in{gst_element_get_static_pad(video_in_, "sink")};
    gst_pad_send_event(video_in.get(), gst_event_new_flush_start());
    for (GstElement* e : video_chain_) {
        gst_element_set_state(e, GST_STATE_NULL);
        buffering_.erase(GST_OBJECT(e));
        gst_bin_remove(GST_BIN(pipeline_.get()), e);
    }
    gst_pad_send_event(video_in.get(), gst_event_new_flush_stop(true));
    media_.main.uri = uri;
    add_stream(uri, video_chain_);
    for (GstElement* e : video_chain_)
        gst_element_sync_state_with_parent(e);
}

void Player::finish_switch()
{
    switch_ = Switch::none;
    // No expose(): waylandsink redraws without the new size, which lays the
    // frame out wrongly or crashes.
    g_object_set(video_sink_, "show-preroll-frame", true, nullptr);
    update_state();
}

void Player::set_volume(double volume)
{
    volume_level_ = std::clamp(volume, 0.0, 1.0);
    gst_stream_volume_set_volume(volume_, GST_STREAM_VOLUME_FORMAT_CUBIC, volume_level_);
}

void Player::set_muted(bool muted)
{
    muted_ = muted;
    gst_stream_volume_set_mute(volume_, muted);
}

// Streaming thread.
void Player::pad_added(GstElement*, GstPad* pad, void* data)
{
    auto* self = static_cast<Player*>(data);

    GstCaps* caps = gst_pad_get_current_caps(pad);
    if (!caps)
        caps = gst_pad_query_caps(pad, nullptr);
    const std::string_view media =
        gst_caps_get_size(caps) > 0 ? gst_structure_get_name(gst_caps_get_structure(caps, 0)) : "";

    GstElement* target = media.starts_with("video/") ? self->video_in_
                       : media.starts_with("audio/") ? self->audio_in_
                       : nullptr;
    gst_caps_unref(caps);
    if (!target)
        return;

    GstPtr<GstPad> sinkpad{gst_element_get_static_pad(target, "sink")};
    if (!gst_pad_is_linked(sinkpad.get()) && gst_pad_link(pad, sinkpad.get()) == GST_PAD_LINK_OK
        && target == self->video_in_ && self->switch_ == Switch::linking) {
        GstElement* decode = GST_ELEMENT(gst_pad_get_parent_element(pad));
        gst_element_post_message(decode, gst_message_new_application(
            GST_OBJECT(decode), gst_structure_new_empty("player-video-linked")));
        gst_object_unref(decode);
    }
}

Player::~Player()
{
    if (pipeline_)
        gst_element_set_state(pipeline_.get(), GST_STATE_NULL);
    if (bus_)
        gst_bus_set_sync_handler(bus_.get(), nullptr, nullptr, nullptr);
    if (overlay_)
        gst_object_unref(overlay_);
}

// Streaming threads.
GstBusSyncReply Player::sync_handler(GstBus*, GstMessage* msg, void* data)
{
    auto* self = static_cast<Player*>(data);

    if (gst_is_wl_display_handle_need_context_message(msg)) {
        GstContext* ctx = gst_wl_display_handle_context_new(self->display_);
        gst_element_set_context(GST_ELEMENT(GST_MESSAGE_SRC(msg)), ctx);
        gst_context_unref(ctx);
        gst_message_unref(msg);
        return GST_BUS_DROP;
    }

    if (gst_is_video_overlay_prepare_window_handle_message(msg)) {
        auto* overlay = GST_VIDEO_OVERLAY(GST_MESSAGE_SRC(msg));
        std::lock_guard lock{self->mutex_};
        if (self->overlay_)
            gst_object_unref(self->overlay_);
        self->overlay_ = GST_VIDEO_OVERLAY(gst_object_ref(overlay));
        gst_video_overlay_set_window_handle(overlay, reinterpret_cast<guintptr>(self->surface_));
        gst_video_overlay_set_render_rectangle(overlay, 0, 0, self->width_, self->height_);
        gst_message_unref(msg);
        return GST_BUS_DROP;
    }

    return GST_BUS_PASS;
}

void Player::play()
{
    if (gst_element_set_state(pipeline_.get(), GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE) {
        handle_bus(); // print the underlying error, if any
        throw std::runtime_error("cannot start playback");
    }
    paused_ = false;
}

void Player::toggle_pause()
{
    paused_ = !paused_;
    update_state();
}

namespace {
std::string format_time(std::int64_t ns)
{
    const std::int64_t s = std::max<std::int64_t>(ns, 0) / GST_SECOND;
    return s >= 3600 ? std::format("{}:{:02}:{:02}", s / 3600, s / 60 % 60, s % 60)
                     : std::format("{:02}:{:02}", s / 60, s % 60);
}
} // namespace

std::optional<double> Player::position() const
{
    std::int64_t ns = 0;
    if (!gst_element_query_position(pipeline_.get(), GST_FORMAT_TIME, &ns) || ns < 0)
        return std::nullopt;
    return static_cast<double>(ns) / GST_SECOND;
}

std::optional<double> Player::duration() const
{
    std::int64_t ns = 0;
    if (!gst_element_query_duration(pipeline_.get(), GST_FORMAT_TIME, &ns) || ns <= 0)
        return std::nullopt;
    return static_cast<double>(ns) / GST_SECOND;
}

void Player::seek_by(double seconds)
{
    std::int64_t position = 0;
    if (!gst_element_query_position(pipeline_.get(), GST_FORMAT_TIME, &position))
        return;
    seek_to(position + static_cast<std::int64_t>(seconds * GST_SECOND));
}

void Player::seek_to_fraction(double fraction)
{
    std::int64_t duration = 0;
    if (!gst_element_query_duration(pipeline_.get(), GST_FORMAT_TIME, &duration) || duration <= 0)
        return;
    seek_to(static_cast<std::int64_t>(std::clamp(fraction, 0.0, 1.0) * static_cast<double>(duration)));
}

void Player::seek_to(std::int64_t position)
{
    std::int64_t duration = 0;
    const bool known = gst_element_query_duration(pipeline_.get(), GST_FORMAT_TIME, &duration)
                       && duration > 0;
    // Short of the end, so the seek still shows a frame.
    if (known)
        position = std::min(position, std::max<std::int64_t>(duration - GST_SECOND, 0));
    position = std::max<std::int64_t>(position, 0);

    // ACCURATE: separate audio and video snap to different keyframes.
    if (!gst_element_seek_simple(pipeline_.get(), GST_FORMAT_TIME,
                                 GstSeekFlags(GST_SEEK_FLAG_FLUSH | GST_SEEK_FLAG_ACCURATE),
                                 position)) {
        std::cerr << "Cannot seek in this stream\n";
        return;
    }
    std::cerr << "Position " << format_time(position);
    if (known)
        std::cerr << " / " << format_time(duration);
    std::cerr << '\n';
}

void Player::update_state()
{
    const bool buffering = std::ranges::any_of(buffering_, [](auto& b) { return b.second < 100; });
    gst_element_set_state(pipeline_.get(), paused_ || buffering || switch_ != Switch::none
                                               ? GST_STATE_PAUSED : GST_STATE_PLAYING);
}

void Player::resize(int width, int height)
{
    std::lock_guard lock{mutex_};
    width_  = width;
    height_ = height;
    if (overlay_) {
        gst_video_overlay_set_render_rectangle(overlay_, 0, 0, width, height);
        gst_video_overlay_expose(overlay_); // redraw while paused
    }
}

int Player::bus_fd() const
{
    GPollFD pfd{};
    gst_bus_get_pollfd(bus_.get(), &pfd);
    return pfd.fd;
}

void Player::handle_bus()
{
    while (GstMessage* msg = gst_bus_pop(bus_.get())) {
        switch (GST_MESSAGE_TYPE(msg)) {
        case GST_MESSAGE_EOS:
            finished_ = true;
            break;
        case GST_MESSAGE_ERROR: {
            GError* raw_err = nullptr;
            char*  dbg     = nullptr;
            gst_message_parse_error(msg, &raw_err, &dbg);
            std::unique_ptr<GError, GErrorDeleter> err{raw_err};
            std::unique_ptr<char, GFreeDeleter>   debug{dbg};
            if (!failed_) // later errors are usually consequences of the first
                std::cerr << "Error from " << GST_OBJECT_NAME(GST_MESSAGE_SRC(msg)) << ": "
                      << err->message << '\n';
            if (debug && !failed_)
                std::cerr << "  debug: " << debug.get() << '\n';
            finished_ = failed_ = true;
            break;
        }
        case GST_MESSAGE_BUFFERING: {
            // Ignore a removed stream (old quality).
            if (!gst_object_has_as_ancestor(GST_MESSAGE_SRC(msg), GST_OBJECT(pipeline_.get())))
                break;
            int percent = 0;
            gst_message_parse_buffering(msg, &percent);
            int& level = buffering_.try_emplace(GST_MESSAGE_SRC(msg), 100).first->second;
            if ((level < 100) != (percent < 100)) {
                level = percent;
                update_state();
            }
            level = percent;
            break;
        }
        case GST_MESSAGE_APPLICATION:
            if (switch_ == Switch::linking
                && gst_message_has_name(msg, "player-video-linked")) {
                switch_ = Switch::seeking;
                GstEvent* seek = gst_event_new_seek(
                    1.0, GST_FORMAT_TIME,
                    GstSeekFlags(GST_SEEK_FLAG_FLUSH | GST_SEEK_FLAG_ACCURATE),
                    GST_SEEK_TYPE_SET, switch_position_, GST_SEEK_TYPE_NONE, -1);
                if (!gst_element_send_event(pipeline_.get(), seek))
                    finish_switch();
            }
            break;
        case GST_MESSAGE_ASYNC_DONE:
            // It carries no seek seqnum; in a switch only the seek's arrives.
            if (switch_ == Switch::seeking)
                finish_switch();
            break;
        case GST_MESSAGE_WARNING: {
            GError* raw_err = nullptr;
            gst_message_parse_warning(msg, &raw_err, nullptr);
            std::unique_ptr<GError, GErrorDeleter> err{raw_err};
            std::cerr << "Warning: " << err->message << '\n';
            break;
        }
        default:
            break;
        }
        gst_message_unref(msg);
    }
}

} // namespace player
