// SPDX-License-Identifier: BSD-2-Clause-Patent
// SM8850 (Canoe / Kaanapali) GCC & UFS register offsets for Redmi K90 Pro Max (myron).
// Verified against mainline Linux drivers/clk/qcom/gcc-kaanapali.c and live myron DTB/sysfs.
#ifndef MYRON_GCC_UFS_H
#define MYRON_GCC_UFS_H

#define MYRON_GCC_BASE                   0x00100000ULL
#define MYRON_UFS_HC_BASE                0x01d84000ULL
#define MYRON_UFS_HC_SIZE                0x3000ULL
#define MYRON_APPS_SMMU_BASE             0x15000000ULL
#define MYRON_APPS_SMMU_SIZE             0xd0000ULL
#define MYRON_UFS_SMMU_STREAM            0x60U

// Power domains (GDSC)
#define MYRON_GCC_UFS_PHY_GDSCR          0x77004U
#define MYRON_GCC_UFS_MEM_PHY_GDSCR      0x9e000U

// Clock branch CBCRs (SM8850 offsets differ from SM8550: AHB=+4, UNIPRO=+4, ICE=+8, AUX/RX1/AGGRE=+12)
// Note: AXI, AHB, UNIPRO, ICE, AUX, and AGGRE_AXI all have hwcg_bit=1 on SM8850, so CLK_OFF=1 when idle is normal.
#define MYRON_GCC_UFS_PHY_AXI_CBCR       0x77018U
#define MYRON_GCC_UFS_PHY_AHB_CBCR       0x77028U
#define MYRON_GCC_UFS_PHY_TX_SYM0_CBCR   0x7702cU
#define MYRON_GCC_UFS_PHY_RX_SYM0_CBCR   0x77030U
#define MYRON_GCC_UFS_PHY_UNIPRO_CBCR    0x7706cU
#define MYRON_GCC_UFS_PHY_ICE_CBCR       0x7707cU
#define MYRON_GCC_UFS_PHY_AUX_CBCR       0x770bcU
#define MYRON_GCC_UFS_PHY_RX_SYM1_CBCR   0x770d8U
#define MYRON_GCC_AGGRE_UFS_AXI_CBCR     0x770f0U

#endif
