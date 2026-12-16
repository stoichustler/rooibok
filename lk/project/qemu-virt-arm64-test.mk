# QEMU virt aarch64 bring-up (shell only; no PCI/virtio/UEFI).
MODULES += \
    app/shell \
    lib/version \

include project/target/qemu-virt-arm64.mk

