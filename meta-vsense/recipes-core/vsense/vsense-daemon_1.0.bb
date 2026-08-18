SUMMARY = "V-SENSE User-Space Profiling Daemon"
LICENSE = "MIT"
LIC_FILES_CHKSUM = "file://${COMMON_LICENSE_DIR}/MIT;md5=0835ade698e0bcf8506ecda2f7b4f302"

SRC_URI = "file://vsensed.c \
           file://Makefile \
           file://vsensed.service"

S = "${WORKDIR}"

inherit systemd

SYSTEMD_SERVICE:${PN} = "vsensed.service"

do_compile() {
    oe_runmake
}

do_install() {
    install -d ${D}${bindir}
    install -m 0755 vsensed ${D}${bindir}/

    install -d ${D}${systemd_unitdir}/system
    install -m 0644 ${WORKDIR}/vsensed.service ${D}${systemd_unitdir}/system/
}
