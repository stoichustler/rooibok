// Copyright 2025 The Fuchsia Authors
//
// Use of this source code is governed by a MIT-style
// license that can be found in the LICENSE file or at
// https://opensource.org/licenses/MIT

#include <lib/arch/arm64/system.h>

#include "physload.h"

void ArchPhysloadBeforeInitMemory() {
#ifdef __ROOIBOK__
  // Stay at EL2 through phys. ArchDoHandoff installs arm64_el2_init_table
  // (Momentum arm64_elX_to_el1) then drops. Dropping here zeros VBAR_EL2 and
  // Guest::Create returns ZX_ERR_NOT_SUPPORTED.
#else
  // Ensure we drop to EL1 first so that we set up our address space there so
  // we can hand that off to the kernel proper without reconstruction.
  arch::ArmDropToEl1WithoutEl2Monitor();
#endif
}
