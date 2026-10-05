#ifndef TLBSEED_CFG_H
#define TLBSEED_CFG_H

/*
 * Upstream self-test defaults (BITEOS_SELFTEST only):
 *   MODE 1 = remap A->B: remote must see MARK_B (no stale TLB)
 *   CONTROL 0 = real tlb_shootdown_page path (not local-only)
 *
 * Bug Hunter may override locally for negative control.
 */
#ifndef TLBSEED_MODE
#define TLBSEED_MODE 1
#endif

#ifndef TLBSEED_CONTROL
#define TLBSEED_CONTROL 0
#endif

#endif /* TLBSEED_CFG_H */
