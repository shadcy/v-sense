SUMMARY = "V-SENSE Out-of-tree Kernel Module"
LICENSE = "GPL-2.0-only"
LIC_FILES_CHKSUM = "file://COPYING;md5=12f884d2ae1ff87c09e5b7ccc2c4ca7e"

inherit module

SRC_URI = "file://Makefile \
           file://vsense.c \
           file://COPYING"

S = "${WORKDIR}"

# The inherit module class handles building and installing the kernel module
