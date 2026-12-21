// Copyright 2026 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef SRC_DEVICES_BOARD_DRIVERS_KEDGE2_KEDGE2_H_
#define SRC_DEVICES_BOARD_DRIVERS_KEDGE2_KEDGE2_H_

#include <fidl/fuchsia.boot.metadata/cpp/fidl.h>
#include <fidl/fuchsia.hardware.platform.bus/cpp/driver/fidl.h>
#include <lib/driver/component/cpp/driver_base.h>

namespace board_kedge2 {

class Kedge2 : public fdf::DriverBase {
 public:
  Kedge2(fdf::DriverStartArgs start_args, fdf::UnownedSynchronizedDispatcher dispatcher)
      : fdf::DriverBase("kedge2", std::move(start_args), std::move(dispatcher)) {}

  zx::result<> Start() override;

 private:
  zx::result<> ClkInit();
  zx::result<> EmmcInit();
  zx::result<fuchsia_boot_metadata::PartitionMap> LoadPartitionMap();

  fdf::WireSyncClient<fuchsia_hardware_platform_bus::PlatformBus> pbus_;
};

}  // namespace board_kedge2

#endif  // SRC_DEVICES_BOARD_DRIVERS_KEDGE2_KEDGE2_H_
