import os

from conan import ConanFile
from conan.errors import ConanInvalidConfiguration
from conan.tools.build import check_min_cppstd
from conan.tools.files import copy, get
from conan.tools.layout import basic_layout
from conan.tools.microsoft import is_msvc
from conan.tools.scm import Version

required_conan_version = ">=2.0.9"


class XBufferConan(ConanFile):
    name = "xbuffer"
    description = ("C++ structs, strings, vectors and maps in one buffer: change the data in place "
                   "and send the bytes, and the receiver checks, reads and changes them directly. "
                   "No serialization, no IDL.")
    license = "MIT"
    url = "https://github.com/conan-io/conan-center-index"
    homepage = "https://github.com/ximicpp/XBuffer"
    topics = ("serialization", "relocatable", "networking", "game-server", "header-only")
    package_type = "header-library"
    settings = "os", "arch", "compiler", "build_type"
    no_copy_source = True

    @property
    def _min_cppstd(self):
        return 20

    @property
    def _compilers_minimum_version(self):
        return {"gcc": "13", "clang": "18", "apple-clang": "21", "msvc": "194"}

    def layout(self):
        basic_layout(self, src_folder="src")

    def package_id(self):
        self.info.clear()

    def validate(self):
        check_min_cppstd(self, self._min_cppstd)
        minimum = self._compilers_minimum_version.get(str(self.settings.compiler))
        if minimum and Version(self.settings.compiler.version) < minimum:
            raise ConanInvalidConfiguration(
                f"{self.ref} requires {self.settings.compiler} {minimum} or newer")
        if str(self.settings.os) in ("Emscripten", "baremetal"):
            raise ConanInvalidConfiguration(f"{self.ref} needs a host with virtual memory")
        if str(self.settings.os) in ("FreeBSD", "OpenBSD"):
            raise ConanInvalidConfiguration(f"{self.ref} is not tested on {self.settings.os}")
        if str(self.settings.arch) == "x86" and str(self.settings.os) in ("Linux", "Android"):
            # There 8-byte scalars are aligned to 4 in a struct, and messages need 8, which takes
            # -malign-double -msse2 -mfpmath=sse in every source file of the program.
            raise ConanInvalidConfiguration(f"{self.ref} does not support x86 {self.settings.os} without -malign-double")

    def source(self):
        get(self, **self.conan_data["sources"][self.version], strip_root=True)

    def build(self):
        pass

    def package(self):
        copy(self, "LICENSE", self.source_folder, os.path.join(self.package_folder, "licenses"))
        copy(self, "*.hpp", os.path.join(self.source_folder, "include"), os.path.join(self.package_folder, "include"))

    # The targets of the project's own CMake package, and what each of them needs.
    _components = {"core": [], "transact": ["core"], "delta": ["transact"], "handshake": ["core"], "evolution": ["core"],
                   "fixed": ["core"], "untyped": ["core"], "csharp": ["core"], "big_endian": ["core"]}

    def package_info(self):
        self.cpp_info.set_property("cmake_file_name", "XBuffer")
        for name, requires in self._components.items():
            component = self.cpp_info.components[name]
            component.set_property("cmake_target_name", f"XBuffer::{name}")
            component.requires = requires
            component.bindirs = []
            component.libdirs = []
        if is_msvc(self):
            # XBUFFER_RECORD uses __VA_OPT__, which needs the conforming preprocessor.
            self.cpp_info.components["core"].cxxflags = ["/Zc:preprocessor", "/Zc:__cplusplus", "/permissive-"]
        self.cpp_info.components["big_endian"].defines = ["XBUFFER_BIG_ENDIAN=1"]
