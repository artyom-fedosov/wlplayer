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
    "audioparsers", "autodetect", "deinterlace", "isomp4", "matroska", "pulse",
    "videofilter", "vpx",
]


class GstPluginsGoodConan(ConanFile):
    name = "gst-plugins-good"
    description = "GStreamer good plugins (playback subset)"
    license = "LGPL-2.1-or-later"
    url = "https://gstreamer.freedesktop.org/"
    # Only loadable plugin modules, no libraries to link against.
    package_type = "shared-library"
    settings = "os", "arch", "compiler", "build_type"

    def configure(self):
        self.settings.rm_safe("compiler.libcxx")
        self.settings.rm_safe("compiler.cppstd")
        self.options["pulseaudio"].with_x11 = False
        self.options["pulseaudio"].with_openssl = False

    def layout(self):
        basic_layout(self, src_folder="src")

    def requirements(self):
        self.requires(f"gst-plugins-base/{self.version}")
        self.requires("zlib/[>=1.2.11 <2]")
        self.requires("libvpx/1.16.0")
        self.requires("pulseaudio/17.0")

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
        tc.project_options["orc"] = "disabled"
        tc.project_options["nls"] = "disabled"
        tc.project_options["examples"] = "disabled"
        tc.project_options["tests"] = "disabled"
        tc.project_options["doc"] = "disabled"
        tc.generate()

    def build(self):
        meson = Meson(self)
        meson.configure()
        meson.build()

    def package(self):
        copy(self, "COPYING", self.source_folder, os.path.join(self.package_folder, "licenses"))
        Meson(self).install()
        rmdir(self, os.path.join(self.package_folder, "lib", "gstreamer-1.0", "pkgconfig"))
        rmdir(self, os.path.join(self.package_folder, "share"))
        rm(self, "*.pdb", self.package_folder, recursive=True)

    def package_info(self):
        self.cpp_info.libdirs = []
        self.cpp_info.includedirs = []
        self.cpp_info.bindirs = []
        self.runenv_info.prepend_path("GST_PLUGIN_PATH", os.path.join(self.package_folder, "lib", "gstreamer-1.0"))
