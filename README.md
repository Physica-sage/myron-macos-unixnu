# UniXNU Stage A / B-1 Build — Redmi K90 Pro Max (`myron`, SM8850)

面向 **REDMI K90 Pro Max（`myron` / 高通 SM8850 Canoe / 16 GB LPDDR5X）** 的纯开源 **UniXNU Format 2** 仓库，目标系统为原生 4 KiB 页表 **macOS 27.3（`26C5035r` / `Mac17,11` / `xnu-12377.121.6`）**。

## 实机里程碑

- **Stage A（已完成）**：`fastboot boot` 纯内存零写入已真机点亮 `BootShim (text_offset=0)` → `SILICIUM_UEFI.fd` → `UniXNU 0.1.0` 图形菜单 → `DarwinBoot` → `XNU 12377.121.6` 4 KiB 详细文字控制台（8 核注册、corecrypto 17 项 FIPS 自检 27 ms 全过、AMFI/Sandbox/ACM/IOKit/APFS 全部加载，零 panic 到达 `Waiting on IOMedia`）。
- **Stage B-1（当前推进）**：固化 `BootShim.S` 零偏移修复，新增默认关闭、严格只读（零写操作码）的 SM8850 UFS/SMMU 诊断探针 `MyronUfsProbe`（精确对齐 `gcc-kaanapali.c` 时钟偏移），用于纯内存验证 UFS 控制器、SMMU 与 LUN 0 GPT 只读链路。

## 合规与数据安全声明

1. **严格零闭源与零私有数据**：本仓库及公开 GitHub Actions 产物仅包含纯开源源码、设备树描述、补丁、`Mu-Silicium` 开源 UEFI 固件（`SILICIUM_UEFI.fd`、`BootShim.bin`）、开源编译的 `xnu-12377.121.6` 原生内核（`mach.development`）及验证日志；**绝不包含或分发**任何苹果专有 IPSW/kext/`kernel.macho`、高通/小米闭源固件或个人设备备份。
2. **Stage A / B-1 零磁盘写入保证**：
   - `myronPkg` UEFI 仅启用开源 `SimpleFbDxe`（1200×2608 @ `0xFC800000`）+ `UniXNURamDiskDxe` + `DarwinBoot`，强制开启纯内存虚拟变量（`PcdEmuVariableNvModeEnable=TRUE`），**零 UFS / GPT / NVRAM / 闭源 DXE**。
   - `MyronUfsProbe` 默认关闭且不含任何 SCSI 写/擦除指令，仅在显式传入 `myron-ufs-probe` 启动参数时执行只读寄存器/SMMU 勘测或只读 GPT 核验。
3. **本地组装最终测试镜像**：从 GitHub Actions 下载纯开源产物后，在本机使用用户合法获取的 Apple `UniversalMac_27.3_26C5035r_Restore.ipsw` 运行纯 Python `XnuPrelink/emit_prelink.py` 完成本地 prelink 与 `boot.img` 封装。

## 许可证

遵循 `BSD-2-Clause-Patent` 许可证，与上游 `UniXNU` 及 `Project-Silicium/Mu-Silicium` 保持一致。
