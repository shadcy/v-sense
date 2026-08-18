SUMMARY = "V-SENSE Custom Image"
LICENSE = "MIT"

inherit core-image

# Add systemd support
DISTRO_FEATURES:append = " systemd"
VIRTUAL-RUNTIME_init_manager = "systemd"

IMAGE_INSTALL:append = " \
    kernel-modules \
    vsense-driver \
    vsense-daemon \
    htop \
    strace \
"

# Set root password to empty for easy login in QEMU
EXTRA_IMAGE_FEATURES += "debug-tweaks"
