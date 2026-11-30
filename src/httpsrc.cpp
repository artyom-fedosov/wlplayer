module;

#include <curl/curl.h>
#include <gst/base/gstbasesrc.h>
#include <gst/gst.h>

module httpsrc;

import std;

namespace player {

namespace {

// Requests grow while reading on; after a seek they start small again, so
// the new position plays quickly.
constexpr std::uint64_t min_chunk = 256 * 1024;
constexpr std::uint64_t max_chunk = 4 * 1024 * 1024;
constexpr int           attempts  = 3;

struct State {
    std::string       uri;
    CURL*             curl        = nullptr;
    std::uint64_t     size        = 0;
    std::uint64_t     next_offset = 0;
    std::uint64_t     chunk       = min_chunk;
    std::atomic<bool> flushing{false};
};

struct Transfer {
    State*                       state;
    std::uint8_t*                data;
    std::size_t                  capacity;
    std::size_t                  length = 0;
    std::optional<std::uint64_t> total;
};

std::size_t on_write(char* p, std::size_t size, std::size_t n, void* data)
{
    auto* t = static_cast<Transfer*>(data);
    const std::size_t bytes = size * n;
    if (t->length + bytes > t->capacity)
        return 0; // Range ignored
    std::memcpy(t->data + t->length, p, bytes);
    t->length += bytes;
    return bytes;
}

std::size_t on_header(char* p, std::size_t size, std::size_t n, void* data)
{
    auto* t = static_cast<Transfer*>(data);
    const std::string_view line{p, size * n};
    if (line.starts_with("HTTP/")) { // a new response, after a redirect
        t->total.reset();
    } else if (line.size() > 14 && g_ascii_strncasecmp(line.data(), "content-range:", 14) == 0) {
        if (const auto slash = line.find('/'); slash != std::string_view::npos) {
            std::uint64_t total = 0;
            const char* first = line.data() + slash + 1;
            if (std::from_chars(first, line.data() + line.size(), total).ec == std::errc{})
                t->total = total;
        }
    }
    return size * n;
}

int on_progress(void* data, curl_off_t, curl_off_t, curl_off_t, curl_off_t)
{
    return static_cast<Transfer*>(data)->state->flushing ? 1 : 0;
}

enum class Fetch { ok, flushing, failed };

Fetch fetch(State& s, std::uint64_t first, std::uint64_t last, Transfer& t, std::string& error)
{
    const std::string range = std::to_string(first) + '-' + std::to_string(last);
    const std::size_t expected = last - first + 1;

    for (int attempt = 1; attempt <= attempts; ++attempt) {
        t.length = 0;
        t.total.reset();
        curl_easy_setopt(s.curl, CURLOPT_RANGE, range.c_str());
        curl_easy_setopt(s.curl, CURLOPT_WRITEDATA, &t);
        curl_easy_setopt(s.curl, CURLOPT_HEADERDATA, &t);
        curl_easy_setopt(s.curl, CURLOPT_XFERINFODATA, &t);

        const CURLcode rc = curl_easy_perform(s.curl);
        if (s.flushing)
            return Fetch::flushing;

        long status = 0;
        curl_easy_getinfo(s.curl, CURLINFO_RESPONSE_CODE, &status);
        if (rc == CURLE_OK && status == 206 && t.length == expected)
            return Fetch::ok;

        if (rc != CURLE_OK)
            error = curl_easy_strerror(rc);
        else if (status == 200)
            error = "the server does not support range requests";
        else if (status != 206)
            error = "HTTP status " + std::to_string(status);
        else
            error = "short response";
        // YouTube sometimes answers 403 and then serves the same request.
        if (status >= 400 && status < 500 && status != 403)
            break;

        GST_WARNING("range %s, attempt %d: %s", range.c_str(), attempt, error.c_str());
        g_usleep(G_USEC_PER_SEC / 4 * attempt);
    }
    return Fetch::failed;
}

} // namespace

} // namespace player

namespace {

using player::State;

struct PlayerRangeSrc {
    GstBaseSrc parent;
    State*     state;
};
struct PlayerRangeSrcClass {
    GstBaseSrcClass parent_class;
};

G_DEFINE_TYPE(PlayerRangeSrc, player_range_src, GST_TYPE_BASE_SRC)

State& state_of(GstBaseSrc* src) { return *reinterpret_cast<PlayerRangeSrc*>(src)->state; }

gboolean range_src_start(GstBaseSrc* src)
{
    State& s = state_of(src);
    s.curl = curl_easy_init();
    if (!s.curl) {
        GST_ELEMENT_ERROR(src, RESOURCE, FAILED, ("curl_easy_init failed"), (nullptr));
        return false;
    }
    curl_easy_setopt(s.curl, CURLOPT_URL, s.uri.c_str());
    curl_easy_setopt(s.curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(s.curl, CURLOPT_MAXREDIRS, 5L);
    curl_easy_setopt(s.curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(s.curl, CURLOPT_CONNECTTIMEOUT, 15L);
    curl_easy_setopt(s.curl, CURLOPT_LOW_SPEED_LIMIT, 1L);
    curl_easy_setopt(s.curl, CURLOPT_LOW_SPEED_TIME, 30L);
    curl_easy_setopt(s.curl, CURLOPT_WRITEFUNCTION, &player::on_write);
    curl_easy_setopt(s.curl, CURLOPT_HEADERFUNCTION, &player::on_header);
    curl_easy_setopt(s.curl, CURLOPT_XFERINFOFUNCTION, &player::on_progress);
    curl_easy_setopt(s.curl, CURLOPT_NOPROGRESS, 0L);

    // The size, from Content-Range.
    std::uint8_t     byte = 0;
    player::Transfer t{.state = &s, .data = &byte, .capacity = 1, .length = 0, .total = {}};
    std::string      error;
    const auto       result = player::fetch(s, 0, 0, t, error);
    if (result == player::Fetch::flushing)
        return false;
    if (result != player::Fetch::ok || !t.total || *t.total == 0) {
        if (error.empty())
            error = "no size in the response";
        GST_ELEMENT_ERROR(src, RESOURCE, OPEN_READ, ("cannot open the stream: %s", error.c_str()),
                          ("%s", s.uri.c_str()));
        return false;
    }
    s.size        = *t.total;
    s.next_offset = 0;
    s.chunk       = player::min_chunk;
    return true;
}

gboolean range_src_stop(GstBaseSrc* src)
{
    State& s = state_of(src);
    if (s.curl)
        curl_easy_cleanup(s.curl);
    s.curl = nullptr;
    return true;
}

gboolean range_src_get_size(GstBaseSrc* src, std::uint64_t* size)
{
    *size = state_of(src).size;
    return state_of(src).size > 0;
}

gboolean range_src_is_seekable(GstBaseSrc*) { return true; }

gboolean range_src_unlock(GstBaseSrc* src)
{
    state_of(src).flushing = true;
    return true;
}

gboolean range_src_unlock_stop(GstBaseSrc* src)
{
    state_of(src).flushing = false;
    return true;
}

GstFlowReturn range_src_create(GstBaseSrc* src, std::uint64_t offset, unsigned, GstBuffer** out)
{
    State& s = state_of(src);
    if (offset >= s.size)
        return GST_FLOW_EOS;

    s.chunk = offset == s.next_offset ? std::min(s.chunk * 2, player::max_chunk)
                                      : player::min_chunk;
    const std::uint64_t length = std::min(s.chunk, s.size - offset);

    GstBuffer* buf = gst_buffer_new_allocate(nullptr, length, nullptr);
    GstMapInfo map;
    gst_buffer_map(buf, &map, GST_MAP_WRITE);
    player::Transfer t{.state = &s, .data = map.data, .capacity = length, .length = 0, .total = {}};
    std::string      error;
    const auto       result = player::fetch(s, offset, offset + length - 1, t, error);
    gst_buffer_unmap(buf, &map);

    if (result != player::Fetch::ok) {
        gst_buffer_unref(buf);
        if (result == player::Fetch::flushing)
            return GST_FLOW_FLUSHING;
        GST_ELEMENT_ERROR(src, RESOURCE, READ, ("cannot read the stream: %s", error.c_str()),
                          ("%s at offset %" G_GUINT64_FORMAT, s.uri.c_str(), offset));
        return GST_FLOW_ERROR;
    }

    GST_BUFFER_OFFSET(buf)     = offset;
    GST_BUFFER_OFFSET_END(buf) = offset + length;
    s.next_offset              = offset + length;
    *out = buf;
    return GST_FLOW_OK;
}

void range_src_finalize(GObject* object)
{
    delete reinterpret_cast<PlayerRangeSrc*>(object)->state;
    G_OBJECT_CLASS(player_range_src_parent_class)->finalize(object);
}

GstStaticPadTemplate src_template =
    GST_STATIC_PAD_TEMPLATE("src", GST_PAD_SRC, GST_PAD_ALWAYS, GST_STATIC_CAPS_ANY);

void player_range_src_class_init(PlayerRangeSrcClass* klass)
{
    curl_global_init(CURL_GLOBAL_DEFAULT);

    G_OBJECT_CLASS(klass)->finalize = range_src_finalize;

    auto* element = GST_ELEMENT_CLASS(klass);
    gst_element_class_add_static_pad_template(element, &src_template);
    gst_element_class_set_static_metadata(element, "HTTP range source", "Source/Network",
                                          "Reads HTTP(S) resources in bounded Range requests",
                                          "player");

    auto* base          = GST_BASE_SRC_CLASS(klass);
    base->start         = range_src_start;
    base->stop          = range_src_stop;
    base->get_size      = range_src_get_size;
    base->is_seekable   = range_src_is_seekable;
    base->unlock        = range_src_unlock;
    base->unlock_stop   = range_src_unlock_stop;
    base->create        = range_src_create;
}

void player_range_src_init(PlayerRangeSrc* self)
{
    self->state = new State;
    gst_base_src_set_format(GST_BASE_SRC(self), GST_FORMAT_BYTES);
}

} // namespace

namespace player {

GstElement* make_range_http_src(const std::string& uri)
{
    auto* src = static_cast<PlayerRangeSrc*>(g_object_new(player_range_src_get_type(), nullptr));
    src->state->uri = uri;
    return GST_ELEMENT(src);
}

} // namespace player
