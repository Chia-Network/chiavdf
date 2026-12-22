import os
import platform
import shutil
import subprocess
import sys
from collections.abc import Callable
from pathlib import Path

from setuptools import Command, Extension, setup
from setuptools.command.build import build
from setuptools.command.build_ext import build_ext
from setuptools.command.install import install

BUILD_HOOKS: list[Callable[..., None]] = []
INSTALL_HOOKS: list[Callable[..., None]] = []


def add_build_hook(hook):
    BUILD_HOOKS.append(hook)


def add_install_hook(hook):
    INSTALL_HOOKS.append(hook)


class HookCommand(Command):
    def __init__(self, dist):
        self.dist = dist
        Command.__init__(self, dist)

    def initialize_options(self, *args):
        self.build_dir = None
        self.install_dir = None

    def finalize_options(self):
        self.set_undefined_options("build", ("build_scripts", "build_dir"))

    def run(self):
        for _ in self.hooks:
            _(install_dir=self.install_dir, build_dir=self.build_dir)


class build_hook(HookCommand):
    hooks = BUILD_HOOKS


class install_hook(HookCommand):
    hooks = INSTALL_HOOKS

    def run(self):
        # finalize_options also runs while generating egg-info/sdist metadata,
        # where instantiating the deprecated install command warns (setuptools
        # "setup.py install is deprecated"). Resolve it only when running.
        self.set_undefined_options("install", ("install_platlib", "install_dir"))
        super().run()


############################################


class CMakeExtension(Extension):
    def __init__(self, name, sourcedir=""):
        Extension.__init__(self, name, sources=["./"])
        self.sourcedir = os.path.abspath(sourcedir)


def copy_binaries(names, install_dir):
    for target in (Path(install_dir) / "chiavdf", Path(install_dir)):
        target.mkdir(parents=True, exist_ok=True)
        for name in names:
            shutil.copy(f"src/{name}", target)


def copy_vdf_client(build_dir, install_dir):
    copy_binaries(
        ["vdf_client", "prover_test", "1weso_test", "2weso_test"], install_dir
    )


def copy_vdf_bench(build_dir, install_dir):
    copy_binaries(["vdf_bench"], install_dir)


def invoke_make(**kwargs):
    subprocess.check_output("make -C src -f Makefile.vdf-client", shell=True)


BUILD_VDF_CLIENT = os.getenv("BUILD_VDF_CLIENT", "Y") == "Y"
BUILD_VDF_BENCH = os.getenv("BUILD_VDF_BENCH", "N") == "Y"


if BUILD_VDF_CLIENT or BUILD_VDF_BENCH:
    add_build_hook(invoke_make)

if BUILD_VDF_CLIENT:
    add_install_hook(copy_vdf_client)

if BUILD_VDF_BENCH:
    add_install_hook(copy_vdf_bench)


class CMakeBuild(build_ext):
    def run(self):
        try:
            subprocess.check_output(["cmake", "--version"])
        except OSError:
            raise RuntimeError(
                "CMake must be installed to build"
                + " the following extensions: "
                + ", ".join(e.name for e in self.extensions)
            )

        for ext in self.extensions:
            self.build_extension(ext)

    def build_extension(self, ext):
        extdir = os.path.abspath(os.path.dirname(self.get_ext_fullpath(ext.name)))
        cmake_args = [
            "-DCMAKE_LIBRARY_OUTPUT_DIRECTORY=" + str(extdir),
            "-DPython_EXECUTABLE=" + sys.executable,
        ]

        cfg = "Debug" if self.debug else "Release"
        build_args = ["--config", cfg]

        if platform.system() == "Windows":
            cmake_args += [
                "-G", "Ninja",
                "-DCMAKE_C_COMPILER=clang-cl",
                "-DCMAKE_CXX_COMPILER=clang-cl",
                "-DCMAKE_ASM_COMPILER=clang-cl",
                "-DCMAKE_BUILD_TYPE=" + cfg,
                "-DCMAKE_LIBRARY_OUTPUT_DIRECTORY_{}={}".format(cfg.upper(), extdir),
            ]
            build_args += ["--parallel"]
        else:
            cmake_args += ["-DCMAKE_BUILD_TYPE=" + cfg]
            build_args += ["--", "-j", "6"]

        env = os.environ.copy()
        env["CXXFLAGS"] = '{} -DVERSION_INFO=\\"{}\\"'.format(
            env.get("CXXFLAGS", ""), self.distribution.get_version()
        )
        subprocess.check_call(["cmake", ext.sourcedir] + cmake_args, env=env)
        subprocess.check_call(["cmake", "--build", "."] + build_args)


build.sub_commands.append(("build_hook", lambda x: True))  # type: ignore
install.sub_commands.append(("install_hook", lambda x: True))  # type: ignore

# Wheel metadata generation on Windows can run with a non-UTF8 default encoding.
# Read `README.md` explicitly as UTF-8 so `long_description` is robust across runners.
_readme_path = Path(__file__).resolve().parent / "README.md"
_long_description = _readme_path.read_text(encoding="utf-8")

setup(
    name="chiavdf",
    author="Florin Chirica",
    author_email="florin@chia.net",
    description="Chia vdf verification (wraps C++)",
    license="Apache-2.0",
    # The wheels contain GMP and, on Windows, MinGW's runtime.
    license_files=["LICENSE", "licenses/README.md", "licenses/*/*"],
    python_requires=">=3.10, <4",
    long_description=_long_description,
    long_description_content_type="text/markdown",
    url="https://github.com/Chia-Network/chiavdf",
    packages=["chiavdf"],
    package_data={"chiavdf": ["py.typed", "__init__.pyi"]},
    ext_modules=[CMakeExtension("chiavdf._chiavdf", "src")],
    cmdclass=dict(
        build_ext=CMakeBuild, install_hook=install_hook, build_hook=build_hook
    ),
    zip_safe=False,
)
