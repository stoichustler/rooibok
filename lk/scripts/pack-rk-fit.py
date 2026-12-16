#!/usr/bin/env python3
"""Pack TFA BL31 + lk.bin as a Rockchip SPL FIT with U-Boot mkimage -f.

Same shape as arch/arm/mach-rockchip/make_fit_atf.sh:
  firmware = atf-1 (entry PT_LOAD)
  loadables = uboot, atf-2, atf-3, ... (other BL31 PT_LOADs, including
  pmusram at 0xfdcd0000). Do not flatten the ELF with objcopy -O binary:
  that either drops pmusram or fills a 4GiB hole.
"""
import argparse
import os
import shutil
import struct
import subprocess
import sys
import tempfile


def unpack_bl31_elf(path):
    with open(path, "rb") as f:
        elf = f.read()
    if elf[0:4] != b"\x7fELF" or elf[4] != 2 or elf[18:20] != b"\xb7\x00":
        raise ValueError("%s is not an AArch64 ELF" % path)
    e_entry, e_phoff = struct.unpack_from("<2Q", elf, 0x18)
    e_phentsize, e_phnum = struct.unpack_from("<2H", elf, 0x36)
    segs = []
    for i in range(e_phnum):
        off = e_phoff + e_phentsize * i
        p_type, _p_flags, p_offset = struct.unpack_from("<LLQ", elf, off)
        if p_type != 1:
            continue
        p_paddr, p_filesz = struct.unpack_from("<2Q", elf, off + 0x18)
        if p_filesz == 0:
            continue
        segs.append((p_paddr, elf[p_offset:p_offset + p_filesz]))
    segs.sort(key=lambda s: s[0])
    if not segs:
        raise ValueError("%s has no PT_LOAD segments" % path)
    return e_entry, segs


STUB_DTS = """\
/dts-v1/;
/ {
	compatible = "radxa,zero-3w", "rockchip,rk3566";
	#address-cells = <2>;
	#size-cells = <2>;
	chosen {
		stdout-path = "serial2:1500000n8";
	};
	memory@0 {
		device_type = "memory";
		reg = <0x0 0x0 0x0 0xf0000000>;
	};
};
"""


def main() -> int:
    p = argparse.ArgumentParser()
    p.add_argument("lk_bin")
    p.add_argument("out_img")
    p.add_argument("--bl31", required=True, help="TFA bl31.elf (not flattened bin)")
    p.add_argument("--dtb", default="", help="optional board DTB")
    args = p.parse_args()

    lk = os.path.abspath(args.lk_bin)
    bl31 = os.path.abspath(args.bl31)
    out = os.path.abspath(args.out_img)
    if not os.path.isfile(lk):
        print("error: %s not found" % lk, file=sys.stderr)
        return 1
    if not os.path.isfile(bl31):
        print("error: %s not found" % bl31, file=sys.stderr)
        return 1

    mkimage = shutil.which("mkimage")
    if not mkimage:
        print("error: mkimage not found. Install: apt install u-boot-tools",
              file=sys.stderr)
        return 1
    if not shutil.which("dtc"):
        print("error: dtc not found. Install: apt install device-tree-compiler",
              file=sys.stderr)
        return 1

    entry, segs = unpack_bl31_elf(bl31)
    fw_i = 0
    for i, (paddr, _data) in enumerate(segs):
        if paddr <= entry < paddr + len(_data) or paddr == entry:
            fw_i = i
            break

    with tempfile.TemporaryDirectory() as td:
        dtb = os.path.join(td, "stub.dtb")
        if args.dtb:
            subprocess.check_call(["cp", os.path.abspath(args.dtb), dtb])
        else:
            subprocess.run(["dtc", "-q", "-I", "dts", "-O", "dtb", "-o", dtb],
                           input=STUB_DTS.encode(), check=True)

        atf_nodes = []
        loadables = ['"uboot"']
        for i, (paddr, data) in enumerate(segs):
            name = "atf-%d" % (i + 1)
            bin_path = os.path.join(td, "bl31_0x%08x.bin" % paddr)
            with open(bin_path, "wb") as f:
                f.write(data)
            extra = ""
            if i == fw_i:
                extra = "\n			entry = <0x%08x>;" % (entry & 0xffffffff)
            atf_nodes.append("""		%s {
			description = "ARM Trusted Firmware";
			data = /incbin/("%s");
			type = "firmware";
			os = "arm-trusted-firmware";
			arch = "arm64";
			compression = "none";
			load = <0x%08x>;%s
		};""" % (name, bin_path, paddr & 0xffffffff, extra))
            if i != fw_i:
                loadables.append('"%s"' % name)
            print("  BL31 PT_LOAD 0x%08x  %u bytes%s" % (
                paddr, len(data), "  (firmware)" if i == fw_i else ""))

        its = os.path.join(td, "lk.its")
        with open(its, "w") as f:
            f.write("""/dts-v1/;

/ {
	description = "Neutron TFA+LK FIT for RK3566 SPL";
	#address-cells = <1>;

	images {
%s
		uboot {
			description = "LK BL33";
			data = /incbin/("%s");
			type = "firmware";
			os = "U-Boot";
			arch = "arm64";
			compression = "none";
			load = <0x00a00000>;
			entry = <0x00a00000>;
		};
		fdt {
			description = "rk3566 dtb";
			data = /incbin/("%s");
			type = "flat_dt";
			arch = "arm64";
			compression = "none";
		};
	};

	configurations {
		default = "conf";
		conf {
			description = "rk3566";
			firmware = "atf-%d";
			loadables = %s;
			fdt = "fdt";
		};
	};
};
""" % ("\n".join(atf_nodes), lk, dtb, fw_i + 1, ", ".join(loadables)))
        subprocess.check_call([mkimage, "-f", its, out])

    with open(out, "rb") as f:
        magic = f.read(4)
    if magic != b"\xd0\x0d\xfe\xed":
        print("error: %s is not a FIT (magic %r)" % (out, magic), file=sys.stderr)
        return 1
    print("packed %u byte FIT -> %s" % (os.path.getsize(out), out))
    return 0


if __name__ == "__main__":
    sys.exit(main())
