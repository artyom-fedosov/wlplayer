import os

from conan import ConanFile
from conan.tools.env import VirtualBuildEnv
from conan.tools.files import copy, get, rm, rmdir
from conan.tools.gnu import PkgConfigDeps
from conan.tools.layout import basic_layout
from conan.tools.meson import Meson, MesonToolchain

required_conan_version = ">=2.0"

# Plugins the player needs; every other optional feature is disabled.
PLUGINS = [
    "app", "audioconvert", "audioresample", "gio", "opus", "pbtypes",
    "playback", "typefind", "videoconvertscale", "volume",
]

# Libraries built by gst-plugins-base: (pkg-config name, library name, requires)
LIBRARIES = [
    ("gstreamer-allocators-1.0", "gstallocators-1.0", ["gstreamer::gstreamer-1.0", "libdrm::libdrm_libdrm"]),
    ("gstreamer-app-1.0", "gstapp-1.0", ["gstreamer::gstreamer-base-1.0"]),
    ("gstreamer-audio-1.0", "gstaudio-1.0", ["gstreamer::gstreamer-base-1.0", "gstreamer-tag-1.0"]),
    ("gstreamer-fft-1.0", "gstfft-1.0", ["gstreamer::gstreamer-1.0"]),
    ("gstreamer-pbutils-1.0", "gstpbutils-1.0", ["gstreamer-audio-1.0", "gstreamer-video-1.0", "gstreamer-tag-1.0"]),
    ("gstreamer-riff-1.0", "gstriff-1.0", ["gstreamer-audio-1.0", "gstreamer-tag-1.0"]),
    ("gstreamer-rtp-1.0", "gstrtp-1.0", ["gstreamer::gstreamer-base-1.0", "gstreamer-audio-1.0"]),
    ("gstreamer-rtsp-1.0", "gstrtsp-1.0", ["gstreamer::gstreamer-base-1.0", "gstreamer-sdp-1.0", "glib::gio-2.0"]),
    ("gstreamer-sdp-1.0", "gstsdp-1.0", ["gstreamer::gstreamer-1.0", "gstreamer-rtp-1.0"]),
    ("gstreamer-tag-1.0", "gsttag-1.0", ["gstreamer::gstreamer-base-1.0", "zlib::zlib"]),
    ("gstreamer-video-1.0", "gstvideo-1.0", ["gstreamer::gstreamer-base-1.0"]),
]


class GstPluginsBaseConan(ConanFile):
    name = "gst-plugins-base"
    description = "GStreamer base plugins and helper libraries (playback subset)"
    license = "LGPL-2.1-or-later"
    url = "https://gstreamer.freedesktop.org/"
    package_type = "shared-library"
    settings = "os", "arch", "compiler", "build_type"

    def configure(self):
        self.settings.rm_safe("compiler.libcxx")
        self.settings.rm_safe("compiler.cppstd")
        self.options["gstreamer"].shared = True
        self.options["glib"].shared = True

    def layout(self):
        basic_layout(self, src_folder="src")

    def requirements(self):
        self.requires(f"gstreamer/{self.version}", transitive_headers=True, transitive_libs=True)
        self.requires("glib/[>=2.78 <3]", transitive_headers=True, transitive_libs=True)
        self.requires("libdrm/2.4.124", transitive_headers=True)
        self.requires("zlib/[>=1.2.11 <2]")
        self.requires("opus/1.6.1")

    def build_requirements(self):
        self.tool_requires("meson/[>=1.4 <2]")
        self.tool_requires("pkgconf/[>=2.2 <4]")
        self.tool_requires("glib/<host_version>")

    def source(self):
        get(self, **self.conan_data["sources"][self.version], strip_root=True)

    def generate(self):
        VirtualBuildEnv(self).generate()
        PkgConfigDeps(self).generate()
        tc = MesonToolchain(self)
        tc.project_options["auto_features"] = "disabled"
        for plugin in PLUGINS:
            tc.project_options[plugin] = "enabled"
        tc.project_options["drm"] = "enabled"
        tc.project_options["gl"] = "disabled"
        tc.project_options["orc"] = "disabled"
        tc.project_options["introspection"] = "disabled"
        tc.project_options["nls"] = "disabled"
        tc.project_options["examples"] = "disabled"
        tc.project_options["tests"] = "disabled"
        tc.project_options["tools"] = "disabled"
        tc.project_options["doc"] = "disabled"
        tc.generate()

    def build(self):
        meson = Meson(self)
        meson.configure()
        meson.build()

    def package(self):
        copy(self, "COPYING", self.source_folder, os.path.join(self.package_folder, "licenses"))
        Meson(self).install()
        rmdir(self, os.path.join(self.package_folder, "lib", "pkgconfig"))
        rmdir(self, os.path.join(self.package_folder, "lib", "gstreamer-1.0", "pkgconfig"))
        rmdir(self, os.path.join(self.package_folder, "share"))
        rm(self, "*.pdb", self.package_folder, recursive=True)

    def package_info(self):
        self.cpp_info.set_property("cmake_file_name", "gst-plugins-base")
        for pc_name, lib, requires in LIBRARIES:
            c = self.cpp_info.components[pc_name]
            c.set_property("pkg_config_name", pc_name)
            c.set_property("cmake_target_name", f"GStreamer::{pc_name}")
            c.libs = [lib]
            c.includedirs = [os.path.join("include", "gstreamer-1.0")]
            c.requires = requires
        # Dependencies used only by the plugin modules, which are dlopen()ed.
        plugins = self.cpp_info.components["plugins"]
        plugins.set_property("cmake_target_name", "gst-plugins-base::plugins")
        plugins.libdirs = []
        plugins.includedirs = []
        plugins.requires = ["opus::opus"]
        self.runenv_info.prepend_path("GST_PLUGIN_PATH", os.path.join(self.package_folder, "lib", "gstreamer-1.0"))
