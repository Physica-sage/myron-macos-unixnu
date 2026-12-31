// SPDX-License-Identifier: BSD-2-Clause-Patent
// Stage B-1 strictly READ-ONLY SM8850 (Canoe / myron) UFS & SMMU diagnostic probe.
// Default-off: touches ZERO MMIO unless boot-arg myron-ufs-probe=1 or 2 is passed.
// Zero SCSI write/erase/unmap/format opcodes exist anywhere in this file.
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IOService.h>
#include <kern/debug.h>
#include <libkern/c++/OSData.h>
#include <libkern/c++/OSString.h>
#include <libkern/libkern.h>
#include <pexpert/pexpert.h>
#include <stdint.h>

#include "MyronGccUfs.h"
#include "MyronUfsSmmu.h"

namespace {

static uint32_t read32 (uintptr_t base, unsigned offset)
{
  return *reinterpret_cast<volatile uint32_t *> (base + offset);
}

static void write32 (uintptr_t base, unsigned offset, uint32_t value)
{
  *reinterpret_cast<volatile uint32_t *> (base + offset) = value;
}

static uintptr_t mapPhys (uint64_t phys, uint64_t length, OSSharedPtr<IOMemoryMap> &keep)
{
  IODeviceMemory *memory = IODeviceMemory::withRange (phys, length);
  if (!memory) {
    return 0;
  }
  keep = OSSharedPtr<IOMemoryMap> (memory->map (kIOMapAnywhere | kIOMapInhibitCache), OSNoRetain);
  memory->release ();
  return keep ? static_cast<uintptr_t> (keep->getVirtualAddress ()) : 0;
}

static void be32 (uint8_t *at, uint32_t value)
{
  at[0] = static_cast<uint8_t> (value >> 24);
  at[1] = static_cast<uint8_t> (value >> 16);
  at[2] = static_cast<uint8_t> (value >> 8);
  at[3] = static_cast<uint8_t> (value);
}

static uint32_t getBe32 (const uint8_t *at)
{
  return (uint32_t (at[0]) << 24) | (uint32_t (at[1]) << 16) |
         (uint32_t (at[2]) << 8) | uint32_t (at[3]);
}

static uint32_t getLe32 (const uint8_t *at)
{
  return uint32_t (at[0]) | (uint32_t (at[1]) << 8) |
         (uint32_t (at[2]) << 16) | (uint32_t (at[3]) << 24);
}

static uint64_t getLe64 (const uint8_t *at)
{
  return uint64_t (getLe32 (at)) | (uint64_t (getLe32 (at + 4)) << 32);
}

static void cacheClean (const void *start, size_t length)
{
  uintptr_t address = reinterpret_cast<uintptr_t> (start) & ~uintptr_t (63);
  uintptr_t end = reinterpret_cast<uintptr_t> (start) + length;
  for (; address < end; address += 64) {
    __asm__ volatile ("dc cvac, %0" :: "r" (address) : "memory");
  }
  __asm__ volatile ("dsb sy" ::: "memory");
}

static void cacheCleanInvalidate (const void *start, size_t length)
{
  uintptr_t address = reinterpret_cast<uintptr_t> (start) & ~uintptr_t (63);
  uintptr_t end = reinterpret_cast<uintptr_t> (start) + length;
  for (; address < end; address += 64) {
    __asm__ volatile ("dc civac, %0" :: "r" (address) : "memory");
  }
  __asm__ volatile ("dsb sy" ::: "memory");
}

static void zero32 (void *start, size_t length)
{
  volatile uint32_t *word = static_cast<volatile uint32_t *> (start);
  for (size_t index = 0; index < length / 4; index++) {
    word[index] = 0;
  }
}

static bool contains (const char *data, size_t length, const char *needle)
{
  size_t wanted = 0;
  while (needle[wanted]) {
    wanted++;
  }
  for (size_t at = 0; at + wanted <= length; at++) {
    size_t index = 0;
    while (index < wanted && data[at + index] == needle[index]) {
      index++;
    }
    if (index == wanted) {
      return true;
    }
  }
  return false;
}

static bool waitSet (uintptr_t base, unsigned offset, uint32_t mask, unsigned loops)
{
  for (unsigned index = 0; index < loops; index++) {
    if ((read32 (base, offset) & mask) == mask) {
      return true;
    }
    IODelay (1);
  }
  return false;
}

struct UfsResult {
  uint32_t ocs;
  uint32_t response;
  uint32_t scsi;
  uint32_t sense;
};

} // namespace

class NativeUfs : public IOService {
  OSDeclareDefaultStructors (NativeUfs)
  void runSurveyOnly (void);
  void runReadOnlyGpt (void);
public:
  IOService *probe (IOService *provider, SInt32 *score) override;
  bool start (IOService *provider) override;
};

OSDefineMetaClassAndStructors (NativeUfs, IOService)

IOService *NativeUfs::probe (IOService *provider, SInt32 *score)
{
  if (OSDynamicCast (IOPlatformExpertDevice, provider)) {
    if (score) {
      *score = 500;
    }
    return this;
  }
  OSObject *property = provider->getProperty ("compatible");
  OSData *data = OSDynamicCast (OSData, property);
  OSString *string = OSDynamicCast (OSString, property);
  bool match = false;
  if (data) {
    const char *text = static_cast<const char *> (data->getBytesNoCopy ());
    match = text && contains (text, data->getLength (), "qcom,ufshc");
  } else if (string) {
    const char *text = string->getCStringNoCopy ();
    match = text && contains (text, string->getLength (), "qcom,ufshc");
  }
  if (!match) {
    return nullptr;
  }
  if (score) {
    *score = 1000;
  }
  return this;
}

void NativeUfs::runSurveyOnly (void)
{
  OSSharedPtr<IOMemoryMap> gccMap, memPhyMap, hcMap, smmuMap;
  uintptr_t gcc = mapPhys (MYRON_GCC_BASE + 0x77000ULL, 0x1000ULL, gccMap);
  uintptr_t memPhy = mapPhys (MYRON_GCC_BASE + 0x9e000ULL, 0x1000ULL, memPhyMap);
  if (!gcc || !memPhy) {
    panic ("MYRON_UFS_P1 gcc map fail %p %p", (void *) gcc, (void *) memPhy);
  }
  const uint32_t gdsc = read32 (gcc, MYRON_GCC_UFS_PHY_GDSCR - 0x77000U);
  const uint32_t memGdsc = read32 (memPhy, 0);
  const uint32_t axi = read32 (gcc, MYRON_GCC_UFS_PHY_AXI_CBCR - 0x77000U);
  const uint32_t ahb = read32 (gcc, MYRON_GCC_UFS_PHY_AHB_CBCR - 0x77000U);
  const uint32_t txs = read32 (gcc, MYRON_GCC_UFS_PHY_TX_SYM0_CBCR - 0x77000U);
  const uint32_t rxs0 = read32 (gcc, MYRON_GCC_UFS_PHY_RX_SYM0_CBCR - 0x77000U);
  const uint32_t unipro = read32 (gcc, MYRON_GCC_UFS_PHY_UNIPRO_CBCR - 0x77000U);
  const uint32_t ice = read32 (gcc, MYRON_GCC_UFS_PHY_ICE_CBCR - 0x77000U);
  const uint32_t aux = read32 (gcc, MYRON_GCC_UFS_PHY_AUX_CBCR - 0x77000U);
  const uint32_t rxs1 = read32 (gcc, MYRON_GCC_UFS_PHY_RX_SYM1_CBCR - 0x77000U);
  const uint32_t aggre = read32 (gcc, MYRON_GCC_AGGRE_UFS_AXI_CBCR - 0x77000U);

  const bool powered = (gdsc & 0x80000000U) != 0;
  // On SM8850 both AXI and AHB have hwcg_bit=1, so CLK_OFF (bit 31) may read 1 while idle.
  const bool busClocks = (axi & 1U) && (ahb & 1U);

  uint32_t cap = 0, ver = 0, isReg = 0, hcs = 0, hce = 0, utrlba = 0, utrlbau = 0, dbr = 0, rsr = 0, cfg = 0;
  unsigned hcOk = 0;
  if (powered && busClocks) {
    uintptr_t hc = mapPhys (MYRON_UFS_HC_BASE, MYRON_UFS_HC_SIZE, hcMap);
    if (hc) {
      cap = read32 (hc, 0x00);
      ver = read32 (hc, 0x08);
      isReg = read32 (hc, 0x20);
      hcs = read32 (hc, 0x30);
      hce = read32 (hc, 0x34);
      utrlba = read32 (hc, 0x50);
      utrlbau = read32 (hc, 0x54);
      dbr = read32 (hc, 0x58);
      rsr = read32 (hc, 0x60);
      if (cap & (1U << 30)) {
        cfg = read32 (hc, 0x300);
      }
      hcOk = 1;
    }
  }

  uint32_t scr0 = 0, idr0 = 0, idr1 = 0, idr2 = 0, gfsr = 0;
  unsigned validSmr = 0, matchIdx = 0xffffU;
  uint32_t matchSmr = 0, matchS2cr = 0;
  MyronSmmuPlan plan;
  plan.error = "unmapped";
  uintptr_t smmu = mapPhys (MYRON_APPS_SMMU_BASE, MYRON_APPS_SMMU_SIZE, smmuMap);
  if (smmu) {
    scr0 = read32 (smmu, 0x00);
    idr0 = read32 (smmu, 0x20);
    idr1 = read32 (smmu, 0x24);
    idr2 = read32 (smmu, 0x28);
    gfsr = read32 (smmu, 0x48);
    unsigned count = idr0 & 0xffU;
    if (count > 128U) count = 128U;
    for (unsigned i = 0; i < count; ++i) {
      uint32_t smr = read32 (smmu, 0x800U + 4U * i);
      if (smr & 0x80000000U) {
        validSmr++;
        uint32_t mask = (smr >> 16) & 0x7fffU;
        if (matchIdx == 0xffffU && (((smr ^ MYRON_UFS_SMMU_STREAM) & 0x7fffU) & ~mask) == 0) {
          matchIdx = i;
          matchSmr = smr;
          matchS2cr = read32 (smmu, 0xc00U + 4U * i);
        }
      }
    }
    const uint64_t fwList = (uint64_t (utrlbau) << 32) | utrlba;
    const uint64_t probeDma = fwList ? fwList : 0x900000000ULL;
    plan = myronPlanUfsSmmu (MYRON_UFS_SMMU_STREAM, probeDma, 16384ULL,
                             [smmu] (unsigned off) { return read32 (smmu, off); });
  }

  panic ("MYRON_UFS_P1 RO-SURVEY\n"
         "gdsc=%08x mem=%08x axi=%08x ahb=%08x\n"
         "uni=%08x ice=%08x aux=%08x agg=%08x\n"
         "tx0=%08x rx0=%08x rx1=%08x\n"
         "hc=%u cap=%08x ver=%08x cfg=%08x\n"
         "hce=%08x hcs=%08x is=%08x rsr=%08x dbr=%08x\n"
         "utrlba=%08x_%08x\n"
         "smmu scr0=%08x id0=%08x id1=%08x id2=%08x gfsr=%08x\n"
         "smr val=%u s60=%x/%08x/%08x plan=%s slot=%u bk=%u",
         gdsc, memGdsc, axi, ahb,
         unipro, ice, aux, aggre,
         txs, rxs0, rxs1,
         hcOk, cap, ver, cfg,
         hce, hcs, isReg, rsr, dbr,
         utrlbau, utrlba,
         scr0, idr0, idr1, idr2, gfsr,
         validSmr, matchIdx, matchSmr, matchS2cr,
         plan.error ? plan.error : "OK", plan.slot, plan.bank);
}

void NativeUfs::runReadOnlyGpt (void)
{
  OSSharedPtr<IOMemoryMap> gccMap, hcMap, smmuMap, regionMap;
  OSSharedPtr<IOBufferMemoryDescriptor> fallbackBuf;
  uintptr_t gcc = mapPhys (MYRON_GCC_BASE + 0x77000ULL, 0x1000ULL, gccMap);
  if (!gcc) {
    panic ("MYRON_UFS_P2 gcc map fail");
  }
  const uint32_t gdsc = read32 (gcc, MYRON_GCC_UFS_PHY_GDSCR - 0x77000U);
  const uint32_t axi = read32 (gcc, MYRON_GCC_UFS_PHY_AXI_CBCR - 0x77000U);
  const uint32_t ahb = read32 (gcc, MYRON_GCC_UFS_PHY_AHB_CBCR - 0x77000U);
  if (!(gdsc & 0x80000000U) || !(axi & 1U) || !(ahb & 1U)) {
    panic ("MYRON_UFS_P2 clocks off gdsc=%08x axi=%08x ahb=%08x", gdsc, axi, ahb);
  }
  uintptr_t hc = mapPhys (MYRON_UFS_HC_BASE, MYRON_UFS_HC_SIZE, hcMap);
  if (!hc) {
    panic ("MYRON_UFS_P2 hc map fail");
  }
  const uint32_t cap = read32 (hc, 0x00);
  const uint32_t hcsBefore = read32 (hc, 0x30);
  const uint32_t hce = read32 (hc, 0x34);
  if (!(hce & 1U) || !(hcsBefore & 1U)) {
    panic ("MYRON_UFS_P2 hc not ready hce=%08x hcs=%08x", hce, hcsBefore);
  }
  if ((cap & (1U << 30)) && (read32 (hc, 0x300) & 1U)) {
    panic ("MYRON_UFS_P2 MCQ active cfg=%08x cap=%08x (SDB refused)", read32 (hc, 0x300), cap);
  }
  const uint32_t dbrBefore = read32 (hc, 0x58);
  const uint32_t tmrBefore = read32 (hc, 0x78);
  if (dbrBefore != 0 || tmrBefore != 0) {
    panic ("MYRON_UFS_P2 busy dbr=%08x tmr=%08x", dbrBefore, tmrBefore);
  }

  uint64_t phys = (uint64_t (read32 (hc, 0x54)) << 32) | read32 (hc, 0x50);
  uint8_t *virt = nullptr;
  const char *dmaSrc = "fw";
  if (phys && !(phys & 0xfffULL)) {
    IOMemoryDescriptor *region = IOMemoryDescriptor::withPhysicalAddress (phys, 16384, kIODirectionInOut);
    if (region) {
      regionMap = OSSharedPtr<IOMemoryMap> (region->map (kIOMapAnywhere), OSNoRetain);
      region->release ();
      if (regionMap) {
        virt = reinterpret_cast<uint8_t *> (regionMap->getVirtualAddress ());
      }
    }
  }
  if (!virt) {
    dmaSrc = "alloc";
    IOBufferMemoryDescriptor *buf = IOBufferMemoryDescriptor::inTaskWithOptions (
        kernel_task,
        static_cast<IOOptionBits> (kIODirectionInOut) |
        static_cast<IOOptionBits> (kIOMemoryPhysicallyContiguous) |
        static_cast<IOOptionBits> (kIOMemoryMapperNone),
        16384, 4096);
    if (!buf) {
      panic ("MYRON_UFS_P2 alloc fail");
    }
    fallbackBuf = OSSharedPtr<IOBufferMemoryDescriptor> (buf, OSNoRetain);
    IOByteCount segLen = 0;
    phys = buf->getPhysicalSegment (0, &segLen, kIOMemoryMapperNone);
    if (!phys || segLen < 16384) {
      panic ("MYRON_UFS_P2 contig fail phys=%llx len=%llu",
             static_cast<unsigned long long> (phys), static_cast<unsigned long long> (segLen));
    }
    virt = static_cast<uint8_t *> (buf->getBytesNoCopy ());
  }

  zero32 (virt, 16384);
  cacheClean (virt, 16384);

  // SM8850 (myron) hardware finding: ABL leaves the UFS link in manual Hibern8 (UICCMD=0x17, IS=0x400).
  // Issue DME_HIBERNATE_EXIT (0x18) before any UTRL DMA transaction.
  if (read32 (hc, 0x90) == 0x17U) {
    if (!waitSet (hc, 0x30, 0x8U, 100000)) {
      panic ("MYRON_UFS_P2 h8exit ucrdy timeout hcs=%08x", read32 (hc, 0x30));
    }
    write32 (hc, 0x20, 0x00000460U);
    write32 (hc, 0x94, 0);
    write32 (hc, 0x98, 0);
    write32 (hc, 0x9c, 0);
    write32 (hc, 0x90, 0x18U);
    if (!waitSet (hc, 0x20, 0x400U, 200000)) {
      panic ("MYRON_UFS_P2 h8exit uccs timeout is=%08x", read32 (hc, 0x20));
    }
    const uint32_t uicRc = read32 (hc, 0x98) & 0xffU;
    if (uicRc != 0 || !waitSet (hc, 0x20, 0x20U, 200000)) {
      panic ("MYRON_UFS_P2 h8exit failed rc=%x is=%08x hcs=%08x",
             uicRc, read32 (hc, 0x20), read32 (hc, 0x30));
    }
    write32 (hc, 0x20, 0x00000460U);
  }

  uintptr_t smmu = mapPhys (MYRON_APPS_SMMU_BASE, MYRON_APPS_SMMU_SIZE, smmuMap);
  if (!smmu) {
    panic ("MYRON_UFS_P2 smmu map fail");
  }

  // Hardware-verified zero-SMMU-write fast path: when phys < 4 GiB and ABL already mapped stream 0x60
  // to an untouched Stage-1-bypass context bank (e.g. SMR[0]=0x80000060 -> CB0 with SCTLR.M=0), keep it!
  unsigned activeBank = 0;
  bool keepAblSmmu = false;
  if (phys + 16384ULL <= 0x100000000ULL) {
    const uint32_t smr0 = read32 (smmu, 0x800U);
    const uint32_t s2cr0 = read32 (smmu, 0xc00U);
    const uint32_t idr1 = read32 (smmu, 0x24U);
    const unsigned pages = 1U << (((idr1 >> 28) & 7U) + 1U);
    if (smr0 == (0x80000000U | MYRON_UFS_SMMU_STREAM) && ((s2cr0 >> 16) & 3U) == 0) {
      const unsigned bk = s2cr0 & 0xffU;
      if ((read32 (smmu, (pages + bk) * 4096U) & 1U) == 0) {
        activeBank = bk;
        keepAblSmmu = true;
      }
    }
  }

  if (!keepAblSmmu) {
    // Stop firmware request list cleanly before SMMU takeover (needed for >4 GiB DRAM buffers).
    write32 (hc, 0x24, 0);
    write32 (hc, 0x60, 0);
    __asm__ volatile ("dsb sy" ::: "memory");
    unsigned stopLoops = 10000;
    while ((read32 (hc, 0x60) & 1U) && stopLoops--) {
      IODelay (10);
    }
    if (read32 (hc, 0x60) & 1U) {
      panic ("MYRON_UFS_P2 rsr did not stop");
    }

    MyronSmmuPlan plan = myronPlanUfsSmmu (MYRON_UFS_SMMU_STREAM, phys, 16384ULL,
                                           [smmu] (unsigned off) { return read32 (smmu, off); });
    if (plan.error) {
      panic ("MYRON_UFS_P2 smmu plan=%s slot=%u smr=%08x s2cr=%08x",
             plan.error, plan.slot, plan.smr, plan.s2cr);
    }
    const char *smmuErr = myronConfigureUfsSmmu (
        plan, MYRON_UFS_SMMU_STREAM,
        [smmu] (unsigned off) { return read32 (smmu, off); },
        [smmu] (unsigned off, uint32_t val) {
          write32 (smmu, off, val);
          __asm__ volatile ("dsb sy" ::: "memory");
        });
    if (smmuErr) {
      panic ("MYRON_UFS_P2 smmu cfg=%s slot=%u bank=%u", smmuErr, plan.slot, plan.bank);
    }
    activeBank = plan.bank;

    write32 (hc, 0x50, static_cast<uint32_t> (phys));
    write32 (hc, 0x54, static_cast<uint32_t> (phys >> 32));
    write32 (hc, 0x20, 0xffffffffU);
    write32 (hc, 0x60, 1);
    if (!waitSet (hc, 0x30, 0x2U, 100000)) {
      panic ("MYRON_UFS_P2 utrl not ready hcs=%08x", read32 (hc, 0x30));
    }
  } else {
    write32 (hc, 0x24, 0);
    write32 (hc, 0x20, 0xffffffffU);
    if (!(read32 (hc, 0x60) & 1U)) {
      write32 (hc, 0x60, 1);
      if (!waitSet (hc, 0x30, 0x2U, 100000)) {
        panic ("MYRON_UFS_P2 utrl not ready hcs=%08x", read32 (hc, 0x30));
      }
    }
  }

  const uint32_t ucdOffset = 4096, rspOffset = 512, prdtOffset = 1024, dataOffset = 8192;

  // Strictly READ-ONLY SCSI command helper (direction is NEVER host-to-device data write)
  auto scsiReadCmd = [&] (uint8_t lun, const uint8_t *cdb, unsigned cdbLen, uint32_t readLen) -> UfsResult {
    uint8_t *utrd = virt;
    uint8_t *ucd = virt + ucdOffset;
    zero32 (utrd, 32);
    zero32 (ucd, 1024 + 16);
    if (readLen) {
      zero32 (virt + dataOffset, 8192);
    }
    ucd[0] = 0x01;                     // COMMAND UPIU
    ucd[1] = readLen ? 0x40 : 0x00;    // R flag (device-to-host) or no data
    ucd[2] = lun;
    ucd[3] = 0;
    be32 (ucd + 12, readLen);
    for (unsigned i = 0; i < cdbLen; ++i) {
      ucd[16 + i] = cdb[i];
    }
    const uint64_t ucdPhys = phys + ucdOffset;
    const uint32_t dd = readLen ? 2U : 0U;   // 2 = device-to-host (read only), 0 = no data
    *reinterpret_cast<uint32_t *> (utrd + 0) = 0x01000000U | (dd << 25);
    *reinterpret_cast<uint32_t *> (utrd + 8) = 0x0fU;
    *reinterpret_cast<uint32_t *> (utrd + 16) = static_cast<uint32_t> (ucdPhys);
    *reinterpret_cast<uint32_t *> (utrd + 20) = static_cast<uint32_t> (ucdPhys >> 32);
    *reinterpret_cast<uint32_t *> (utrd + 24) = (512U >> 2) | ((rspOffset >> 2) << 16);
    *reinterpret_cast<uint32_t *> (utrd + 28) = (readLen ? 1U : 0U) | ((prdtOffset >> 2) << 16);
    if (readLen) {
      const uint64_t dataPhys = phys + dataOffset;
      uint8_t *prd = ucd + prdtOffset;
      *reinterpret_cast<uint32_t *> (prd + 0) = static_cast<uint32_t> (dataPhys);
      *reinterpret_cast<uint32_t *> (prd + 4) = static_cast<uint32_t> (dataPhys >> 32);
      *reinterpret_cast<uint32_t *> (prd + 12) = readLen - 1;
    }
    cacheClean (virt, 16384);
    write32 (hc, 0x20, 0xffffffffU);
    write32 (hc, 0x58, 1);
    UfsResult res = { 0xf, 0xff, 0xff, 0 };
    bool done = false;
    for (unsigned loops = 0; loops < 200000; ++loops) {
      if (!(read32 (hc, 0x58) & 1U)) {
        done = true;
        break;
      }
      IODelay (1);
    }
    cacheCleanInvalidate (virt, 16384);
    if (!done) {
      return res;
    }
    res.ocs = *reinterpret_cast<volatile uint32_t *> (utrd + 8) & 0xffU;
    const uint8_t *rsp = ucd + rspOffset;
    res.response = rsp[6];
    res.scsi = rsp[7];
    res.sense = ((rsp[36] & 0xfU) << 16) | (uint32_t (rsp[46]) << 8) | rsp[47];
    return res;
  };

  // Query READ ATTRIBUTE helper (bCurrentPowerMode idn=0x02)
  auto queryReadAttr = [&] (uint8_t idn, uint32_t *valOut) -> uint32_t {
    uint8_t *utrd = virt;
    uint8_t *ucd = virt + ucdOffset;
    zero32 (utrd, 32);
    zero32 (ucd, 1024 + 16);
    ucd[0] = 0x16;   // QUERY REQUEST
    ucd[3] = 1;
    ucd[5] = 0x01;   // Standard Read Request
    ucd[12] = 0x03;  // READ ATTRIBUTE
    ucd[13] = idn;
    const uint64_t ucdPhys = phys + ucdOffset;
    *reinterpret_cast<uint32_t *> (utrd + 0) = 0x01000000U;
    *reinterpret_cast<uint32_t *> (utrd + 8) = 0x0fU;
    *reinterpret_cast<uint32_t *> (utrd + 16) = static_cast<uint32_t> (ucdPhys);
    *reinterpret_cast<uint32_t *> (utrd + 20) = static_cast<uint32_t> (ucdPhys >> 32);
    *reinterpret_cast<uint32_t *> (utrd + 24) = (512U >> 2) | ((rspOffset >> 2) << 16);
    *reinterpret_cast<uint32_t *> (utrd + 28) = (prdtOffset >> 2) << 16;
    cacheClean (virt, 16384);
    write32 (hc, 0x20, 0xffffffffU);
    write32 (hc, 0x58, 1);
    for (unsigned loops = 0; loops < 200000; ++loops) {
      if (!(read32 (hc, 0x58) & 1U)) {
        cacheCleanInvalidate (virt, 16384);
        const uint8_t *rsp = ucd + rspOffset;
        *valOut = getBe32 (rsp + 20);
        return *reinterpret_cast<volatile uint32_t *> (utrd + 8) & 0xffU;
      }
      IODelay (1);
    }
    return 0xfU;
  };

  uint32_t pwrBefore = 0, pwrAfter = 0;
  const uint32_t q0 = queryReadAttr (0x02, &pwrBefore);
  // Wake UFS device well-known LU 0xD0 to ACTIVE (0x11) if in PowerDown (0x33) — zero user data touched
  UfsResult wake = { 0, 0, 0, 0 };
  if (pwrBefore != 0x11U) {
    const uint8_t ssu[6] = { 0x1b, 0, 0, 0, 0x10, 0 };
    wake = scsiReadCmd (0xd0, ssu, 6, 0);
    for (unsigned ms = 0; ms < 50; ++ms) {
      IODelay (1000);
    }
  }
  const uint32_t q1 = queryReadAttr (0x02, &pwrAfter);

  const uint8_t tur[6] = { 0x00, 0, 0, 0, 0, 0 };
  UfsResult turRes = { 0xf, 0xff, 0xff, 0 };
  for (unsigned attempt = 0; attempt < 4; ++attempt) {
    turRes = scsiReadCmd (0, tur, 6, 0);
    if (turRes.ocs == 0 && turRes.scsi == 0) {
      break;
    }
  }
  if (turRes.ocs != 0 || turRes.scsi != 0) {
    panic ("MYRON_UFS_P2 TUR fail src=%s phys=%llx bank=%u\n"
           "q0=%x pwr=%x->%x q1=%x wake=%x/%x/%x\n"
           "tur ocs=%x resp=%x scsi=%x sense=%06x is=%08x",
           dmaSrc, static_cast<unsigned long long> (phys), activeBank, q0, pwrBefore, pwrAfter, q1,
           wake.ocs, wake.response, wake.scsi,
           turRes.ocs, turRes.response, turRes.scsi, turRes.sense, read32 (hc, 0x20));
  }

  // INQUIRY (0x12, 36 B) on LUN 0
  char vendorProd[25];
  for (unsigned i = 0; i < 24; ++i) vendorProd[i] = '?';
  vendorProd[24] = '\0';
  const uint8_t inq[6] = { 0x12, 0, 0, 0, 36, 0 };
  const UfsResult inqRes = scsiReadCmd (0, inq, 6, 36);
  if (inqRes.ocs == 0 && inqRes.scsi == 0) {
    const uint8_t *d = virt + dataOffset;
    for (unsigned i = 0; i < 24; ++i) {
      uint8_t c = d[8 + i];
      vendorProd[i] = (c >= 32 && c <= 126) ? static_cast<char> (c) : ' ';
    }
  }

  // READ CAPACITY (10) (0x25, 8 B) on LUN 0
  uint32_t lastLba = 0, blockBytes = 0;
  const uint8_t rc10[10] = { 0x25, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
  const UfsResult capRes = scsiReadCmd (0, rc10, 10, 8);
  if (capRes.ocs == 0 && capRes.scsi == 0) {
    lastLba = getBe32 (virt + dataOffset);
    blockBytes = getBe32 (virt + dataOffset + 4);
  }

  // READ (10) (0x28) LUN 0 LBA 1 (Primary GPT Header, 4096 B)
  uint64_t gptSig = 0, entLba = 0;
  uint32_t numEnt = 0, entSize = 0;
  const uint8_t rd1[10] = { 0x28, 0, 0, 0, 0, 1, 0, 0, 1, 0 };
  const UfsResult gptRes = scsiReadCmd (0, rd1, 10, 4096);
  if (gptRes.ocs == 0 && gptRes.scsi == 0) {
    const uint8_t *hdr = virt + dataOffset;
    gptSig = getLe64 (hdr + 0);
    entLba = getLe64 (hdr + 72);
    numEnt = getLe32 (hdr + 80);
    entSize = getLe32 (hdr + 84);
  }

  // READ (10) LUN 0 GPT entry #33 (sda34 = userdata) at LBA entLba + 1, byte offset 128
  uint64_t udFirst = 0, udLast = 0;
  char udName[17];
  udName[0] = '\0';
  UfsResult entRes = { 0xf, 0xff, 0xff, 0 };
  if (gptSig == 0x5452415020494645ULL && entLba == 2 && entSize == 128 && numEnt >= 34) {
    const uint8_t rd3[10] = { 0x28, 0, 0, 0, 0, 3, 0, 0, 1, 0 };
    entRes = scsiReadCmd (0, rd3, 10, 4096);
    if (entRes.ocs == 0 && entRes.scsi == 0) {
      // Entry 33 is index 1 inside LBA 3 (each 4096 B block holds 32 x 128 B entries)
      const uint8_t *e = virt + dataOffset + 128;
      udFirst = getLe64 (e + 32);
      udLast = getLe64 (e + 40);
      unsigned k = 0;
      for (unsigned i = 0; i < 16; ++i) {
        const uint32_t ch = uint32_t (e[56 + i * 2]) | (uint32_t (e[57 + i * 2]) << 8);
        if (!ch) break;
        udName[k++] = (ch >= 32U && ch <= 126U) ? static_cast<char> (ch) : '?';
      }
      udName[k] = '\0';
    }
  }

  panic ("MYRON_UFS_P2 RO-GPT PASS?\n"
         "src=%s phys=%llx bank=%u pwr=%x->%x\n"
         "inq=[%s]\n"
         "cap10=%x/%x last=%u blksz=%u\n"
         "gpt=%x/%x sig=%016llx nent=%u esz=%u\n"
         "sda34=%x/%x name=[%s]\n"
         "ud_first=%llu ud_last=%llu",
         dmaSrc, static_cast<unsigned long long> (phys), activeBank, pwrBefore, pwrAfter,
         vendorProd,
         capRes.ocs, capRes.scsi, lastLba, blockBytes,
         gptRes.ocs, gptRes.scsi, static_cast<unsigned long long> (gptSig), numEnt, entSize,
         entRes.ocs, entRes.scsi, udName,
         static_cast<unsigned long long> (udFirst),
         static_cast<unsigned long long> (udLast));
}

bool NativeUfs::start (IOService *provider)
{
  unsigned probeMode = 0;
  PE_parse_boot_argn ("myron-ufs-probe", &probeMode, sizeof (probeMode));
  if (!probeMode || !OSDynamicCast (IOPlatformExpertDevice, provider)) {
    return false;
  }
  if (probeMode == 1) {
    runSurveyOnly ();
  }
  if (probeMode == 2) {
    runReadOnlyGpt ();
  }
  return false;
}
