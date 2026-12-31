# UniXNU Stage A Build — Redmi K90 Pro Max (`myron`, SM8850)

面向 **REDMI K90 Pro Max（`myron` / 高通 SM8850 Canoe / 16 GB LPDDR5X）** 的纯开源 **UniXNU Format 2** 阶段 A 仓库，目标系统为原生 4 KiB 页表 **macOS 27.3（`26C5035r` / `Mac17,11` / `xnu-12377.121.6`）**。

## 合规与数据安全声明

1. **严格零闭源与零私有数据**：本仓库及公开 GitHub Actions 产物仅包含纯开源源码、设备树描述、补丁、`Mu-Silicium` 开源 UEFI 固件（`SILICIUM_UEFI.fd`、`BootShim.bin`）、开源编译的 `xnu-12377.121.6` 原生内核（`mach.development`）及验证日志；**绝不包含或分发**任何苹果专有 IPSW/kext/`kernel.macho`、高通/小米闭源固件或个人设备备份。
2. **阶段 A 零磁盘写入保证**：
   - `myronPkg` UEFI 仅启用开源 `SimpleFbDxe`（1200×2608 @ `0xFC800000`）+ `UniXNURamDiskDxe` + `DarwinBoot`，强制开启纯内存虚拟变量（`PcdEmuVariableNvModeEnable=TRUE`），**零 UFS / GPT / NVRAM / 闭源 DXE**。
   - `myron_macos27_4k_defconfig` 禁用一切 UFS 存储与持久化写盘驱动，仅用于 `fastboot boot` 纯内存临时启动至 XNU 4 KiB 详细文字控制台。
3. **本地组装最终测试镜像**：从 GitHub Actions 下载纯开源产物后，在本机使用用户合法获取的 Apple `UniversalMac_27.3_26C5035r_Restore.ipsw` 运行纯 Python `XnuPrelink/emit_prelink.py` 完成本地 prelink 与 `boot.img` 封装。

## 许可证

遵循 `BSD-2-Clause-Patent` 许可证，与上游 `UniXNU` 及 `Project-Silicium/Mu-Silicium` 保持一致。
