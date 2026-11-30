module;

#include <gst/gst.h>

export module location;

import std;

export namespace player {

// Throws std::runtime_error if `location` is neither a URI nor a file path.
std::string location_to_uri(const std::string& location);

} // namespace player

namespace player {

namespace {
struct GErrorDeleter {
    void operator()(GError* e) const { g_error_free(e); }
};
struct GFreeDeleter {
    void operator()(void* p) const { g_free(p); }
};
} // namespace

std::string location_to_uri(const std::string& location)
{
    if (gst_uri_is_valid(location.c_str()))
        return location;

    GError* raw_err = nullptr;
    std::unique_ptr<char, GFreeDeleter> u{gst_filename_to_uri(location.c_str(), &raw_err)};
    std::unique_ptr<GError, GErrorDeleter> err{raw_err};
    if (!u)
        throw std::runtime_error("invalid location: " + std::string{err->message});
    return u.get();
}

} // namespace player
