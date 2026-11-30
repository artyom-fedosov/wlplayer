// Seekable HTTP source using bounded Range requests: YouTube throttles
// open-ended ones (as curlhttpsrc/souphttpsrc send) below playback speed.
module;

#include <gst/gst.h>

export module httpsrc;

import std;

export namespace player {

GstElement* make_range_http_src(const std::string& uri);

} // namespace player
