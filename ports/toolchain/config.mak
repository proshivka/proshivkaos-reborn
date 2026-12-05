# Reproducible bootstrap toolchain for proshivkaOS C++ runtime.
# musl-cross-make builds a GENERIC Linux/musl toolchain; its libc is NOT
# copied over the custom proshivkaOS musl sysroot.
#
# This file is tracked by the project. build.sh copies it into
# musl-cross-make/config.mak before building, because that checkout's own
# .gitignore (upstream convention) excludes config.mak.
TARGET = x86_64-linux-musl
OUTPUT = $(abspath $(dir $(lastword $(MAKEFILE_LIST)))/output)
BINUTILS_VER = 2.33.1
GCC_VER = 14.2.0
MUSL_VER = 1.2.5
GMP_VER = 6.1.2
MPC_VER = 1.1.0
MPFR_VER = 4.0.2
LINUX_VER =
GCC_CONFIG += --enable-languages=c,c++ --disable-nls --disable-multilib
GCC_CONFIG += --disable-libquadmath --disable-libgomp --disable-libvtv
BUILD = x86_64-apple-darwin
