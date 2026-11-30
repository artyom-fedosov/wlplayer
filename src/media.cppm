module;

#include <glib.h>
#include <gst/gst.h>

export module media;

import std;
import location;

export namespace player {

struct Stream {
    std::string uri;
};

struct Quality {
    std::string label;
    std::string uri;
    int         height = 0;
};

struct Media {
    std::string           title;
    Stream                main;  // video, or the only stream
    std::optional<Stream> audio;
    bool ranged = false;         // use httpsrc (YouTube)

    // Best first; `quality` is the one in `main`.
    std::vector<Quality> qualities;
    std::size_t          quality = 0;
};

bool is_youtube_url(const std::string& location);

// e.g. {"--cookies-from-browser", "firefox"}, for when YouTube asks to sign in.
using YtdlpArgs = std::vector<std::string>;

Media resolve_media(const std::string& location, const YtdlpArgs& ytdlp_args = {});

} // namespace player

namespace player {

namespace {

struct GErrorDeleter {
    void operator()(GError* e) const { g_error_free(e); }
};
struct GFreeDeleter {
    void operator()(void* p) const { g_free(p); }
};
struct GstUriDeleter {
    void operator()(GstUri* u) const { gst_uri_unref(u); }
};

// The player decodes VP8/VP9 and Opus; no HLS/DASH fragments, no HDR (VP9
// profile 2).
constexpr const char* ytdlp_formats =
    "all[vcodec~='^(vp9|vp09\\.00|vp8)'][acodec=none][protocol=https],"
    "ba[acodec=opus][protocol=https]";
constexpr const char* ytdlp_combined =
    "b[vcodec~='^(vp9|vp09\\.00|vp8)'][acodec=opus][height<=1080][protocol=https]";
// URLs have no spaces, so the title is the rest of the line.
constexpr const char* ytdlp_line =
    "%(format_id)s %(height)s %(fps)s %(vcodec)s %(acodec)s %(tbr)s %(url)s %(title)s";
// Software VP9 decoding above this is heavy.
constexpr int default_max_height = 1080;

std::string lowercase(std::string s)
{
    for (char& c : s)
        c = g_ascii_tolower(c);
    return s;
}

struct YtdlpError : std::runtime_error {
    std::string messages;
    explicit YtdlpError(std::string m) : std::runtime_error{"yt-dlp failed"}, messages{std::move(m)} {}
};

// stderr is captured to tell errors apart, then printed.
std::string run_ytdlp(const std::vector<const char*>& args)
{
    std::vector<const char*> argv{"yt-dlp"};
    argv.insert(argv.end(), args.begin(), args.end());
    argv.push_back(nullptr);

    char*  raw_out = nullptr;
    char*  raw_log = nullptr;
    int    status  = 0;
    GError* raw_err = nullptr;
    const bool spawned = g_spawn_sync(nullptr, const_cast<char**>(argv.data()), nullptr,
                                      G_SPAWN_SEARCH_PATH, nullptr, nullptr,
                                      &raw_out, &raw_log, &status, &raw_err);
    std::unique_ptr<char, GFreeDeleter>   out{raw_out};
    std::unique_ptr<char, GFreeDeleter>   log{raw_log};
    std::unique_ptr<GError, GErrorDeleter> err{raw_err};
    if (!spawned) {
        if (g_error_matches(err.get(), G_SPAWN_ERROR, G_SPAWN_ERROR_NOENT))
            throw std::runtime_error(
                "playing YouTube needs yt-dlp in PATH (source build/conan/conanrun.sh)");
        throw std::runtime_error("cannot run yt-dlp: " + std::string{err->message});
    }
    std::cerr << log.get();
    if (!g_spawn_check_wait_status(status, nullptr))
        throw YtdlpError{log.get()};
    return out.get();
}

struct Format {
    std::string id, vcodec, acodec, url;
    int         height = 0;
    double      fps = 0, tbr = 0;
};

double number(std::string_view v)
{
    double d = 0;
    std::from_chars(v.data(), v.data() + v.size(), d); // "NA" stays 0
    return d;
}

std::vector<Format> parse_formats(const std::string& out, std::string& title)
{
    std::vector<Format> formats;
    for (auto range : std::views::split(out, '\n')) {
        const std::string_view line{range.begin(), range.end()};
        std::array<std::string_view, 7> f;
        std::size_t pos = 0;
        bool        ok  = true;
        for (auto& field : f) {
            const auto space = line.find(' ', pos);
            if (space == std::string_view::npos) { ok = false; break; }
            field = line.substr(pos, space - pos);
            pos   = space + 1;
        }
        if (!ok)
            continue;
        if (!gst_uri_is_valid(std::string{f[6]}.c_str()))
            throw std::runtime_error("yt-dlp returned an invalid stream URL");
        formats.push_back({.id = std::string{f[0]}, .vcodec = std::string{f[3]},
                           .acodec = std::string{f[4]}, .url = std::string{f[6]},
                           .height = static_cast<int>(number(f[1])), .fps = number(f[2]),
                           .tbr = number(f[5])});
        title = line.substr(pos);
    }
    if (title == "NA")
        title.clear();
    return formats;
}

std::string quality_label(const Format& f)
{
    std::string label = std::to_string(f.height) + 'p';
    if (f.fps > 30)
        label += std::to_string(std::lround(f.fps));
    if (f.id.ends_with("-sr")) // YouTube's AI upscaling
        label += " (upscaled)";
    return label;
}

Media resolve_youtube(const std::string& url, const YtdlpArgs& extra)
{
    std::cerr << "Resolving " << url << " with yt-dlp...\n";

    std::vector<const char*> common{
        "--no-playlist", "--no-warnings",
        "--replace-in-metadata", "title", "\\s+", " ", "--print", ytdlp_line};
    for (const std::string& a : extra)
        common.push_back(a.c_str());
    auto run = [&](const char* format) {
        std::vector<const char*> args = common;
        for (const char* a : {"-f", format, "--", url.c_str()})
            args.push_back(a);
        return run_ytdlp(args);
    };

    Media media;
    media.ranged = true;

    const bool cookies = !extra.empty();
    std::string out;
    try {
        try {
            out = run(ytdlp_formats);
        } catch (const YtdlpError& e) {
            if (!e.messages.contains("Requested format is not available"))
                throw;
            std::cerr << "No separate VP9/VP8 + Opus formats; trying a combined format...\n";
            out = run(ytdlp_combined);
        }
    } catch (const YtdlpError& e) {
        if (!e.messages.contains("Sign in to confirm"))
            throw;
        if (cookies)
            throw std::runtime_error(
                "YouTube refused even with the given cookies: sign in to YouTube in that "
                "browser (open youtube.com there once), then try again");
        throw std::runtime_error(
            "YouTube asks for a signed-in session. Sign in to YouTube in your browser, then\n"
            "  player --cookies-from-browser firefox <url>\n"
            "(or chrome, chromium, brave, edge, opera, vivaldi; or --cookies cookies.txt)");
    }
    const std::vector<Format> formats = parse_formats(out, media.title);

    std::vector<Format> video;
    for (const Format& f : formats) {
        if (f.vcodec == "none") {
            if (!media.audio)
                media.audio = Stream{f.url};
        } else if (f.acodec != "none") {
            media.main = Stream{f.url};
            media.audio.reset();
            return media;
        } else if (f.height > 0) {
            video.push_back(f);
        }
    }
    if (video.empty() || !media.audio)
        throw std::runtime_error("yt-dlp found no playable video and audio formats");

    auto better = [](const Format& a, const Format& b) {
        const bool a9 = !a.vcodec.starts_with("vp8"), b9 = !b.vcodec.starts_with("vp8");
        return a9 != b9 ? a9 : a.tbr > b.tbr;
    };
    std::ranges::sort(video, [&](const Format& a, const Format& b) {
        if (a.height != b.height) return a.height > b.height;
        if (a.fps != b.fps)       return a.fps > b.fps;
        if (a.id.ends_with("-sr") != b.id.ends_with("-sr")) return b.id.ends_with("-sr");
        return better(a, b);
    });
    for (const Format& f : video) {
        std::string label = quality_label(f);
        if (media.qualities.empty() || media.qualities.back().label != label)
            media.qualities.push_back({std::move(label), f.url, f.height});
    }

    media.quality = media.qualities.size() - 1;
    for (std::size_t i = 0; i < media.qualities.size(); ++i) {
        const Quality& q = media.qualities[i];
        if (q.height <= default_max_height && !q.label.ends_with("(upscaled)")) {
            media.quality = i;
            break;
        }
    }
    media.main = Stream{media.qualities[media.quality].uri};
    return media;
}

} // namespace

bool is_youtube_url(const std::string& location)
{
    std::unique_ptr<GstUri, GstUriDeleter> uri{gst_uri_from_string(location.c_str())};
    if (!uri || !gst_uri_get_scheme(uri.get()) || !gst_uri_get_host(uri.get()))
        return false;

    const std::string scheme = lowercase(gst_uri_get_scheme(uri.get()));
    if (scheme != "http" && scheme != "https")
        return false;

    const std::string host = lowercase(gst_uri_get_host(uri.get()));
    for (std::string_view domain : {"youtube.com", "youtu.be", "youtube-nocookie.com"}) {
        if (host == domain
            || (host.size() > domain.size() && host.ends_with(domain)
                && host[host.size() - domain.size() - 1] == '.'))
            return true;
    }
    return false;
}

Media resolve_media(const std::string& location, const YtdlpArgs& ytdlp_args)
{
    gst_init(nullptr, nullptr); // GstUri's type is registered by gst_init
    if (is_youtube_url(location))
        return resolve_youtube(location, ytdlp_args);
    Media media;
    media.main = Stream{location_to_uri(location)};
    return media;
}

} // namespace player
