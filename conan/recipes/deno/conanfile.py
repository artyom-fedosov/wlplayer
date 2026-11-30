import os
import stat

from conan import ConanFile
from conan.errors import ConanInvalidConfiguration
from conan.tools.files import get

required_conan_version = ">=2.0"


class DenoConan(ConanFile):
    name = "deno"
    description = "Deno JavaScript runtime (prebuilt), which yt-dlp uses for YouTube"
    license = "MIT"
    url = "https://deno.com/"
    package_type = "application"
    settings = "os", "arch"

    def validate(self):
        if self.settings.os != "Linux" or str(self.settings.arch) not in self.conan_data["sources"][self.version]:
            raise ConanInvalidConfiguration("only the Linux x86_64/armv8 executables are packaged")

    def package(self):
        get(self, **self.conan_data["sources"][self.version][str(self.settings.arch)],
            destination=os.path.join(self.package_folder, "bin"))
        # Conan's unzip does not keep the executable bit.
        exe = os.path.join(self.package_folder, "bin", "deno")
        os.chmod(exe, os.stat(exe).st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)

    def package_info(self):
        self.cpp_info.includedirs = []
        self.cpp_info.libdirs = []
        self.cpp_info.bindirs = ["bin"]
