import os

from conan import ConanFile
from conan.tools.env import VirtualBuildEnv
from conan.tools.files import apply_conandata_patches, copy, export_conandata_patches, get, rm, rmdir
from conan.tools.gnu import PkgConfigDeps
from conan.tools.layout import basic_layout
from conan.tools.meson import Meson, MesonToolchain

required_conan_version = ">=2.0"

# Plugins the player needs; every other optional feature is disabled.
# curl: curlhttpsrc, the http(s) source (also used for YouTube streams).
PLUGINS = ["curl", "openh264", "videoparsers", "wayland"]


class GstPluginsBadConan(ConanFile):
    name = "gst-plugins-bad"
    description = "GStreamer bad plugins (waylandsink and playback subset)"
    license = "LGPL-2.1-or-later"
    url = "https://gstreamer.freedesktop.org/"
    package_type = "shared-library"
    settings = "os", "arch", "compiler", "build_type"

    def configure(self):
        self.settings.rm_safe("compiler.libcxx")
        self.settings.rm_safe("compiler.cppstd")
        self.options["wayland"].shared = True

    def export_sources(self):
        export_conandata_patches(self)

    def layout(self):
        basic_layout(self, src_folder="src")

    def requirements(self):
        self.requires(f"gst-plugins-base/{self.version}", transitive_headers=True, transitive_libs=True)
        self.requires("wayland/1.24.0", transitive_headers=True, transitive_libs=True)
        self.requires("libdrm/2.4.124", transitive_headers=True)
        self.requires("openh264/2.6.0")
        self.requires("libcurl/8.21.0")

    def build_requirements(self):
        self.tool_requires("meson/[>=1.4 <2]")
        self.tool_requires("pkgconf/[>=2.2 <4]")
        self.tool_requires("glib/<host_version>")
        self.tool_requires("wayland/<host_version>")  # wayland-scanner
        self.tool_requires("wayland-protocols/1.45")

    def source(self):
        get(self, **self.conan_data["sources"][self.version], strip_root=True)
        apply_conandata_patches(self)

    def generate(self):
        VirtualBuildEnv(self).generate()
        deps = PkgConfigDeps(self)
        deps.build_context_activated = ["wayland-protocols"]
        deps.generate()
        tc = MesonToolchain(self)
        tc.project_options["auto_features"] = "disabled"
        for plugin in PLUGINS:
            tc.project_options[plugin] = "enabled"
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
        self.cpp_info.set_property("cmake_file_name", "gst-plugins-bad")

        wl = self.cpp_info.components["gstreamer-wayland-1.0"]
        wl.set_property("pkg_config_name", "gstreamer-wayland-1.0")
        wl.set_property("cmake_target_name", "GStreamer::gstreamer-wayland-1.0")
        wl.libs = ["gstwayland-1.0"]
        wl.includedirs = [os.path.join("include", "gstreamer-1.0")]
        wl.requires = [
            "gst-plugins-base::gstreamer-video-1.0",
            "gst-plugins-base::gstreamer-allocators-1.0",
            "wayland::wayland-client",
            "libdrm::libdrm_libdrm",
        ]

        cp = self.cpp_info.components["gstreamer-codecparsers-1.0"]
        cp.set_property("pkg_config_name", "gstreamer-codecparsers-1.0")
        cp.set_property("cmake_target_name", "GStreamer::gstreamer-codecparsers-1.0")
        cp.libs = ["gstcodecparsers-1.0"]
        cp.includedirs = [os.path.join("include", "gstreamer-1.0")]
        cp.requires = ["gst-plugins-base::gstreamer-video-1.0"]

        # Dependencies used only by the plugin modules, which are dlopen()ed.
        plugins = self.cpp_info.components["plugins"]
        plugins.set_property("cmake_target_name", "gst-plugins-bad::plugins")
        plugins.libdirs = []
        plugins.includedirs = []
        plugins.requires = ["openh264::openh264", "libcurl::curl"]

        self.runenv_info.prepend_path("GST_PLUGIN_PATH", os.path.join(self.package_folder, "lib", "gstreamer-1.0"))
