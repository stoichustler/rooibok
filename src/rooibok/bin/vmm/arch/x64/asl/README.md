Hub: [../../../../notes/rooibok.md](../../../../notes/rooibok.md). Sibling (arm64 DTB): [../../arm64/dts/README.md](../../arm64/dts/README.md).

This directory contains ACPI tables given to our x86 guests.

Changes to the `asl` files need to be manually compiled into binary `aml`
files. This can be done with the `build-blobs.sh` script in the
`//src/rooibok/scripts` directory.
