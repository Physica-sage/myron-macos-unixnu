#!/usr/bin/env python3
"""Stage A zero-write & zero-binary offline security audit for myron-macos-unixnu."""

from __future__ import annotations

import re
import sys
import tomllib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

FORBIDDEN_EXTS = {
    ".dtb", ".dtbo", ".img", ".bin", ".mbn", ".fw", ".tlv",
    ".dmg", ".ipsw", ".aea", ".macho", ".elf", ".efi", ".fd", ".dbr",
    ".mp4", ".mov", ".zip", ".gz", ".xz", ".zst", ".tar",
}

FORBIDDEN_UEFI_TOKENS = [
    "UfsDxe", "UFSDxe", "UfsBlockIo", "GptSplitDxe", "SdccDxe",
    "NorFlashDxe", "FvbDxe", "EnvDxe", "TzDxe", "ScmDxe", "DDRInfoDxe",
    "aston", "SecParti", "QcomBds", "NvmExpressDxe",
]


def fail(msg: str) -> None:
    raise SystemExit(f"AUDIT FAIL: {msg}")


def main() -> None:
    # 1. Zero binary files anywhere in repository
    for p in ROOT.rglob("*"):
        if ".git" in p.parts:
            continue
        if p.is_file() and p.suffix.lower() in FORBIDDEN_EXTS:
            fail(f"forbidden binary file in pure-source repo: {p.relative_to(ROOT)}")

    # 2. UEFI zero-UFS / zero-vendor / volatile-variable invariant
    uefi_files = [
        ROOT / "uefi-overlay/Platforms/Xiaomi/myronPkg/myron.dsc",
        ROOT / "uefi-overlay/Platforms/Xiaomi/myronPkg/myron.fdf",
        ROOT / "uefi-overlay/Platforms/Xiaomi/myronPkg/Include/DXE.inc",
        ROOT / "uefi-overlay/Platforms/Xiaomi/myronPkg/Include/APRIORI.inc",
        ROOT / "uefi-overlay/Platforms/Xiaomi/myronPkg/Include/RAW.inc",
    ]
    for uf in uefi_files:
        if not uf.is_file():
            fail(f"missing UEFI file: {uf.relative_to(ROOT)}")
        active_lines = [
            ln.split("#", 1)[0]
            for ln in uf.read_text(encoding="utf-8").splitlines()
        ]
        txt = "\n".join(active_lines)
        for tok in FORBIDDEN_UEFI_TOKENS:
            if re.search(rf"\b{re.escape(tok)}\b", txt, re.IGNORECASE):
                fail(f"forbidden UEFI token '{tok}' found in {uf.relative_to(ROOT)}")

    dsc_txt = (ROOT / "uefi-overlay/Platforms/Xiaomi/myronPkg/myron.dsc").read_text(encoding="utf-8")
    if "PcdEmuVariableNvModeEnable|TRUE" not in dsc_txt:
        fail("myron.dsc must explicitly set gEfiMdeModulePkgTokenSpaceGuid.PcdEmuVariableNvModeEnable|TRUE")

    # 3. Validate board.toml Stage A invariants
    board = tomllib.loads((ROOT / "board.toml").read_text(encoding="utf-8"))
    if board["board"]["os_profile"] != "macos-27.3-26C5035r":
        fail("board.toml os_profile must be macos-27.3-26C5035r")
    if board["arch"]["page_size"] != 4096:
        fail("board.toml arch.page_size must be 4096 for SM8850 (TGran16=0)")
    if board["adt"]["chosen"]["u32"].get("kernel-ctrr-to-be-enabled") != 0:
        fail("board.toml must set kernel-ctrr-to-be-enabled = 0 on SM8850")
    if board["payload"]["runtime"].get("enabled") is not False:
        fail("Stage A must keep [payload.runtime] enabled = false")

    # 4. Validate defconfig Stage B-1 invariants (4K, read-only UFS probe only, no OwnerData/SourceStorage)
    cfg = (ROOT / "configs/myron_macos27_4k_defconfig").read_text(encoding="utf-8")
    for req in [
        "CONFIG_XNU_ARM64_16K_PAGES=n",
        'CONFIG_XNU_CRYPTO_BOOTSTRAP="source"',
        "CONFIG_XNU_DT_PANIC_REGION=y",
        "CONFIG_XNU_NATIVE_ARCH_TIMER=y",
    ]:
        if req not in cfg:
            fail(f"defconfig missing required line: {req}")
    for bad in ["CONFIG_XNU_SOURCE_STORAGE=y", "CONFIG_XNU_OWNER_DATA_MOUNT=y"]:
        if bad in cfg:
            fail(f"Stage B-1 defconfig must not enable write-capable storage option: {bad}")

    # 4b. Verify BootShim text_offset=0 fix and strictly read-only UFS probe source
    shim_txt = (ROOT / "uefi-overlay/BootShim/BootShim.S").read_text(encoding="utf-8")
    if ".quad 0" not in shim_txt or ".quad FD_BASE" in shim_txt:
        fail("BootShim.S must set ARM64 text_offset to .quad 0 (P3.39 myron ABL fix)")
    probe_src = (ROOT / "package/MyronUfsProbe.cpp").read_text(encoding="utf-8")
    for forbidden_tok in ("0x2a", "0x2A", "0x8a", "0x8A", "0x42", "WRITE_10", "WRITE_16", "UNMAP", "FORMAT_UNIT"):
        if forbidden_tok in probe_src:
            fail(f"Forbidden write/erase SCSI token '{forbidden_tok}' in MyronUfsProbe.cpp")
    if 'PE_parse_boot_argn ("myron-ufs-probe"' not in probe_src:
        fail("MyronUfsProbe.cpp must stay opt-in behind myron-ufs-probe boot-arg")

    # 5. Validate SoC and device patch series files exist
    total_patches = 0
    for srel in ("soc/sm8850/patches/xnu-12377/series", "patches/xnu-12377/series"):
        spath = ROOT / srel
        if not spath.is_file():
            fail(f"missing patch series: {srel}")
        lines = [ln.strip() for ln in spath.read_text(encoding="utf-8").splitlines()
                 if ln.strip() and not ln.strip().startswith("#")]
        if not lines:
            fail(f"empty patch series: {srel}")
        for pn in lines:
            pp = spath.parent / pn
            if not pp.is_file() or pp.stat().st_size == 0:
                fail(f"missing or empty patch: {srel} -> {pn}")
        total_patches += len(lines)

    print(
        f"PASS: Stage A zero-write & zero-binary audit ok "
        f"(page_size=4096, os=macos-27.3-26C5035r, {total_patches} patches, volatile UEFI vars)"
    )


if __name__ == "__main__":
    main()
