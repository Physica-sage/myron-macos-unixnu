// SPDX-License-Identifier: BSD-2-Clause-Patent
// ARM SMMUv2 / QSMMU-v500 VA64 bypass planner & configurator for SM8850 UFS stream 0x60.
// Plan before any SMMU write; never disables an active translating context bank.
#ifndef MYRON_UFS_SMMU_H
#define MYRON_UFS_SMMU_H

#include <stdint.h>

struct MyronSmmuPlan {
  unsigned slot = 0xffffffffU;
  unsigned bank = 0;
  unsigned pages = 0;
  uint32_t smr = 0;
  uint32_t s2cr = 0;
  bool reuse = false;
  bool move = false;
  const char *error = nullptr;
};

static inline unsigned myronSmmuAddressBits(unsigned code)
{
  switch (code) {
    case 0: return 32;
    case 1: return 36;
    case 2: return 40;
    case 3: return 42;
    case 4: return 44;
    case 5: return 48;
    default: return 0;
  }
}

template <class Read>
static inline MyronSmmuPlan myronPlanUfsSmmuBank(uint16_t stream, uint64_t dma, uint64_t bytes,
                                                 Read read, unsigned bankFromTop)
{
  MyronSmmuPlan p;
  uint32_t idr0 = read(0x20), idr2 = read(0x28);
  unsigned count = idr0 & 255U;
  if (!(idr0 & (1U << 30)) || !(idr2 & (1U << 12))) {
    p.error = "SMMU AArch64 stage 1 unsupported";
    return p;
  }
  for (unsigned shift = 0; shift <= 8; shift += 4) {
    unsigned bits = myronSmmuAddressBits((idr2 >> shift) & 15U);
    if (!bits || !bytes || dma >= (1ULL << bits) || bytes > (1ULL << bits) - dma) {
      p.error = "DMA exceeds SMMU address width";
      return p;
    }
  }
  uint32_t idr1 = read(0x24);
  unsigned banks = idr1 & 255U;
  p.pages = 1U << (((idr1 >> 28) & 7U) + 1U);
  // SM8850 (QSMMU-v500) live hardware idr1=0x60000051 -> 128 global pages + 81 banks = 0xD1000 within 1 MiB MMIO window.
  if ((idr1 >> 31) || !count || p.pages > 128U || banks < 2U || banks > 128U ||
      (p.pages + banks) * 4096U > 0x100000U) {
    p.error = "unsupported SMMU geometry";
    return p;
  }
  if (count > 128U) count = 128U;
  if (bankFromTop >= banks - 1U) {
    p.error = "no free context bank";
    return p;
  }
  p.bank = banks - 1U - bankFromTop;
  unsigned matches = 0;
  for (unsigned i = 0; i < count; ++i) {
    uint32_t smr = read(0x800U + 4U * i);
    if (!(smr & 0x80000000U)) {
      if (!p.reuse && !p.move) p.slot = i;
      continue;
    }
    uint32_t s2cr = read(0xc00U + 4U * i);
    uint32_t mask = (smr >> 16) & 0x7fffU;
    bool match = ((smr ^ stream) & 0xffffU & ~mask) == 0;
    bool ourBank = ((s2cr >> 16) & 3U) == 0 && (s2cr & 255U) == p.bank;
    if (match) {
      ++matches;
      if (matches > 1U || mask) {
        p.slot = i;
        p.smr = smr;
        p.s2cr = s2cr;
        p.error = "conflicting UFS stream mapping";
        return p;
      }
      if (ourBank) {
        p.reuse = true;
        p.slot = i;
      } else if (((s2cr >> 16) & 3U) == 0 && (s2cr & 255U) < banks &&
                 (read((p.pages + (s2cr & 255U)) * 4096U) & 1U) == 0) {
        // Exact unmasked stream match on an existing bypass bank (e.g. ABL CB0): safe to move S2CR[slot] to p.bank.
        p.move = true;
        p.slot = i;
        p.smr = smr;
        p.s2cr = s2cr;
      } else {
        p.slot = i;
        p.smr = smr;
        p.s2cr = s2cr;
        p.error = "conflicting UFS stream mapping";
        return p;
      }
    } else if (ourBank) {
      p.slot = i;
      p.smr = smr;
      p.s2cr = s2cr;
      p.error = "reserved context bank already used";
      return p;
    }
  }
  uint32_t sctlr = read((p.pages + p.bank) * 4096U);
  if ((sctlr & 1U) || (p.reuse && (sctlr || read(0x1000U + 4U * p.bank) != 0x10000U ||
                                   (read(0x1800U + 4U * p.bank) & ~1U)))) {
    p.error = "reserved context bank not bypass";
    return p;
  }
  if (p.slot == 0xffffffffU) {
    p.error = "no free stream-match group";
  }
  return p;
}

template <class Read>
static inline MyronSmmuPlan myronPlanUfsSmmu(uint16_t stream, uint64_t dma, uint64_t bytes, Read read)
{
  constexpr unsigned kBankAttempts = 8;
  MyronSmmuPlan first = myronPlanUfsSmmuBank(stream, dma, bytes, read, 0);
  if (!first.error) return first;
  auto retryable = [](const char *e) {
    return !__builtin_strcmp(e, "reserved context bank already used") ||
           !__builtin_strcmp(e, "reserved context bank not bypass") ||
           !__builtin_strcmp(e, "conflicting UFS stream mapping");
  };
  if (!retryable(first.error)) return first;
  for (unsigned attempt = 1; attempt < kBankAttempts; ++attempt) {
    MyronSmmuPlan next = myronPlanUfsSmmuBank(stream, dma, bytes, read, attempt);
    if (!next.error) return next;
    if (!retryable(next.error)) break;
  }
  return first;
}

template <class Read, class Write>
static inline const char *myronConfigureUfsSmmu(const MyronSmmuPlan &p, uint16_t stream,
                                                Read read, Write write)
{
  if (p.error) return p.error;
  unsigned cb = (p.pages + p.bank) * 4096U;
  if (!p.reuse) write(cb, 0);
  if (read(cb) != 0) return "SMMU bypass disable readback";
  if (read(0x1800U + 4U * p.bank) != 1U) write(0x1800U + 4U * p.bank, 1U);
  if (!p.reuse) write(0x1000U + 4U * p.bank, 0x10000U);
  if (read(0x1800U + 4U * p.bank) != 1U || read(0x1000U + 4U * p.bank) != 0x10000U || read(cb) != 0)
    return "SMMU VA64 bypass readback";
  if (!p.reuse) {
    write(0xc00U + 4U * p.slot, p.bank);
    if (read(0xc00U + 4U * p.slot) != p.bank) return "SMMU stream context readback";
    if (!p.move) {
      write(0x800U + 4U * p.slot, 0x80000000U | stream);
    }
  }
  if (read(0x800U + 4U * p.slot) != (0x80000000U | stream) ||
      read(0xc00U + 4U * p.slot) != p.bank)
    return "SMMU stream mapping readback";
  return nullptr;
}

#endif
