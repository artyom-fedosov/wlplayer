import os
import stat

from conan import ConanFile
from conan.errors import ConanInvalidConfiguration
from conan.tools.files import download

required_conan_version = ">=2.0"


class YtDlpConan(ConanFile):
    name = "yt-dlp"
    description = "yt-dlp standalone Linux executable (bundles its own Python)"
    license = "Unlicense"
    url = "https://github.com/yt-dlp/yt-dlp"
    package_type = "application"
    settings = "os", "arch"

    def validate(self):
        if self.settings.os != "Linux" or str(self.settings.arch) not in self.conan_data["sources"][self.version]:
            raise ConanInvalidConfiguration("only the Linux x86_64/armv8 executables are packaged")

    def package(self):
        # A prebuilt executable: nothing to build, so fetch it straight into the package.
        exe = os.path.join(self.package_folder, "bin", "yt-dlp")
        download(self, **self.conan_data["sources"][self.version][str(self.settings.arch)], filename=exe)
        os.chmod(exe, os.stat(exe).st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)

    def package_info(self):
        self.cpp_info.includedirs = []
        self.cpp_info.libdirs = []
        self.cpp_info.bindirs = ["bin"]
