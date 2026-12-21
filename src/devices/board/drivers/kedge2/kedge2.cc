// Copyright 2026 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "kedge2.h"

#include <fidl/fuchsia.boot.metadata/cpp/fidl.h>
#include <fidl/fuchsia.hardware.clockimpl/cpp/fidl.h>
#include <fidl/fuchsia.hardware.platform.bus/cpp/fidl.h>
#include <fidl/fuchsia.hardware.sdmmc/cpp/fidl.h>
#include <fidl/fuchsia.io/cpp/wire.h>
#include <lib/ddk/platform-defs.h>
#include <lib/driver/component/cpp/composite_node_spec.h>
#include <lib/driver/component/cpp/driver_export.h>
#include <lib/driver/component/cpp/node_add_args.h>
#include <zircon/status.h>

#include <cstdlib>
#include <string>
#include <vector>

#include <bind/fuchsia/clock/cpp/bind.h>
#include <bind/fuchsia/cpp/bind.h>
#include <bind/fuchsia/hardware/clock/cpp/bind.h>
#include <rapidjson/document.h>

namespace fdf {
using namespace fuchsia_driver_framework;
}

namespace board_kedge2 {
namespace fpbus = fuchsia_hardware_platform_bus;
namespace fclkimpl = fuchsia_hardware_clockimpl;

// u-boot-kedge2 arch/arm/dts/rk3588s.dtsi clock-controller@fd7c0000
static constexpr uint64_t kCruPhys = 0xfd7c0000;
static constexpr uint64_t kCruSize = 0x5c000;

// include/dt-bindings/clock/rk3588-cru.h
static constexpr uint32_t kHclkEmmc = 312;
static constexpr uint32_t kAclkEmmc = 313;
static constexpr uint32_t kCclkEmmc = 314;
static constexpr uint32_t kBclkEmmc = 315;
static constexpr uint32_t kTmclkEmmc = 316;

// u-boot-kedge2 arch/arm/dts/rk3588s.dtsi sdhci@fe2e0000
static constexpr uint64_t kEmmcPhys = 0xfe2e0000;
static constexpr uint64_t kEmmcSize = 0x10000;
static constexpr uint32_t kEmmcSpi = 205;

zx::result<> Kedge2::ClkInit() {
  static const std::vector<fpbus::Mmio> mmios{
      {{
          .base = kCruPhys,
          .length = kCruSize,
      }},
  };

  const fclkimpl::ClockIdsMetadata clock_ids{
      {.clock_nodes = std::vector<fclkimpl::ClockNodeDescriptor>{
           fclkimpl::ClockNodeDescriptor{{.clock_id = kHclkEmmc, .name = "hclk_emmc"}},
           fclkimpl::ClockNodeDescriptor{{.clock_id = kAclkEmmc, .name = "aclk_emmc"}},
           fclkimpl::ClockNodeDescriptor{{.clock_id = kCclkEmmc, .name = "cclk_emmc"}},
           fclkimpl::ClockNodeDescriptor{{.clock_id = kBclkEmmc, .name = "bclk_emmc"}},
           fclkimpl::ClockNodeDescriptor{{.clock_id = kTmclkEmmc, .name = "tmclk_emmc"}},
       }}};
  const fit::result encoded_clock_ids = fidl::Persist(clock_ids);
  if (!encoded_clock_ids.is_ok()) {
    FDF_LOG(ERROR, "encode clock ids: %s",
            encoded_clock_ids.error_value().FormatDescription().c_str());
    return zx::error(encoded_clock_ids.error_value().status());
  }

  // rk3588s.dtsi assigned-clocks BCLK_EMMC=200MHz, TMCLK_EMMC=24MHz; enable the
  // rest of the sdhci clocks.
  const fclkimpl::InitMetadata clock_init{
      {.steps = {
           {{.id = kHclkEmmc, .call = fclkimpl::InitCall::WithEnable({})}},
           {{.id = kAclkEmmc, .call = fclkimpl::InitCall::WithEnable({})}},
           {{.id = kCclkEmmc, .call = fclkimpl::InitCall::WithEnable({})}},
           {{.id = kBclkEmmc, .call = fclkimpl::InitCall::WithEnable({})}},
           {{.id = kTmclkEmmc, .call = fclkimpl::InitCall::WithEnable({})}},
           {{.id = kBclkEmmc, .call = fclkimpl::InitCall::WithRateHz(200'000'000)}},
           {{.id = kTmclkEmmc, .call = fclkimpl::InitCall::WithRateHz(24'000'000)}},
       }}};
  const fit::result encoded_clock_init = fidl::Persist(clock_init);
  if (!encoded_clock_init.is_ok()) {
    FDF_LOG(ERROR, "encode clock init: %s",
            encoded_clock_init.error_value().FormatDescription().c_str());
    return zx::error(encoded_clock_init.error_value().status());
  }

  const std::vector<fpbus::Metadata> metadata{
      {{
          .id = fclkimpl::wire::ClockIdsMetadata::kSerializableName,
          .data = encoded_clock_ids.value(),
      }},
      {{
          .id = fclkimpl::wire::InitMetadata::kSerializableName,
          .data = encoded_clock_init.value(),
      }},
  };

  fpbus::Node dev;
  dev.name() = "rk-clk";
  dev.vid() = PDEV_VID_KHADAS;
  dev.pid() = PDEV_PID_KEDGE2;
  dev.did() = PDEV_DID_RK_CLK;
  dev.mmio() = mmios;
  dev.metadata() = metadata;

  fidl::Arena<> fidl_arena;
  fdf::Arena arena('CLK_');
  auto result = pbus_.buffer(arena)->NodeAdd(fidl::ToWire(fidl_arena, dev));
  if (!result.ok()) {
    FDF_LOG(ERROR, "NodeAdd rk-clk: %s", result.FormatDescription().c_str());
    return zx::error(result.status());
  }
  if (result->is_error()) {
    FDF_LOG(ERROR, "NodeAdd rk-clk: %s", zx_status_get_string(result->error_value()));
    return zx::error(result->error_value());
  }
  FDF_LOG(INFO, "kedge2: added rk-clk pdev 0xfd7c0000");
  return zx::ok();
}

zx::result<std::string> ReadPkgFile(fdf::Namespace& incoming, const char* path) {
  zx::result file_client =
      incoming.Open<fuchsia_io::File>(path, fuchsia_io::Flags::kPermReadBytes);
  if (file_client.is_error() || !file_client->is_valid()) {
    FDF_LOG(ERROR, "open %s: %s", path, file_client.status_string());
    return zx::error(ZX_ERR_NOT_FOUND);
  }
  fidl::WireSyncClient file(std::move(file_client.value()));
  fidl::WireResult seek = file->Seek(fuchsia_io::wire::SeekOrigin::kEnd, 0);
  if (!seek.ok() || !seek->is_ok()) {
    FDF_LOG(ERROR, "seek end %s", path);
    return zx::error(ZX_ERR_IO);
  }
  const uint64_t size = seek->value()->offset_from_start;
  fidl::WireResult rewind = file->Seek(fuchsia_io::wire::SeekOrigin::kStart, 0);
  if (!rewind.ok() || !rewind->is_ok()) {
    FDF_LOG(ERROR, "seek start %s", path);
    return zx::error(ZX_ERR_IO);
  }
  fidl::WireResult read = file->Read(size);
  if (!read.ok() || !read->is_ok()) {
    FDF_LOG(ERROR, "read %s", path);
    return zx::error(ZX_ERR_IO);
  }
  auto data = read->value()->data;
  return zx::ok(std::string(reinterpret_cast<const char*>(data.data()), data.size()));
}

zx::result<uint64_t> ParseU64(const rapidjson::Value& v) {
  if (v.IsUint64()) {
    return zx::ok(v.GetUint64());
  }
  if (v.IsUint()) {
    return zx::ok(static_cast<uint64_t>(v.GetUint()));
  }
  if (v.IsString()) {
    const char* s = v.GetString();
    char* end = nullptr;
    const unsigned long long n = std::strtoull(s, &end, 0);
    if (end == s || *end != '\0') {
      return zx::error(ZX_ERR_INVALID_ARGS);
    }
    return zx::ok(static_cast<uint64_t>(n));
  }
  return zx::error(ZX_ERR_INVALID_ARGS);
}

zx::result<fuchsia_boot_metadata::PartitionMap> Kedge2::LoadPartitionMap() {
  constexpr char kPath[] = "/pkg/data/kedge2-partition-map.json";
  zx::result json = ReadPkgFile(*incoming(), kPath);
  if (json.is_error()) {
    return json.take_error();
  }

  rapidjson::Document doc;
  doc.Parse(json->c_str());
  if (doc.HasParseError() || !doc.IsObject() || !doc.HasMember("block_size") ||
      !doc.HasMember("block_count") || !doc.HasMember("partitions") ||
      !doc["partitions"].IsArray()) {
    FDF_LOG(ERROR, "parse %s", kPath);
    return zx::error(ZX_ERR_INVALID_ARGS);
  }

  zx::result block_size = ParseU64(doc["block_size"]);
  zx::result block_count = ParseU64(doc["block_count"]);
  if (block_size.is_error() || block_count.is_error()) {
    FDF_LOG(ERROR, "block_size/block_count in %s", kPath);
    return zx::error(ZX_ERR_INVALID_ARGS);
  }

  fuchsia_boot_metadata::PartitionGuid zeros{};
  std::vector<fuchsia_boot_metadata::Partition> parts;
  for (const auto& p : doc["partitions"].GetArray()) {
    if (!p.IsObject() || !p.HasMember("name") || !p["name"].IsString() || !p.HasMember("start")) {
      FDF_LOG(ERROR, "partition entry in %s", kPath);
      return zx::error(ZX_ERR_INVALID_ARGS);
    }
    zx::result start = ParseU64(p["start"]);
    if (start.is_error()) {
      FDF_LOG(ERROR, "partition start in %s", kPath);
      return zx::error(ZX_ERR_INVALID_ARGS);
    }
    uint64_t count = 0;
    if (p.HasMember("count")) {
      zx::result c = ParseU64(p["count"]);
      if (c.is_error()) {
        FDF_LOG(ERROR, "partition count in %s", kPath);
        return zx::error(ZX_ERR_INVALID_ARGS);
      }
      count = c.value();
    } else {
      if (start.value() >= block_count.value()) {
        FDF_LOG(ERROR, "partition start past end of device");
        return zx::error(ZX_ERR_INVALID_ARGS);
      }
      count = block_count.value() - start.value();
    }
    if (count == 0) {
      FDF_LOG(ERROR, "partition count 0 in %s", kPath);
      return zx::error(ZX_ERR_INVALID_ARGS);
    }
    parts.push_back(fuchsia_boot_metadata::Partition{{
        .type_guid = zeros,
        .unique_guid = zeros,
        .first_block = start.value(),
        .last_block = start.value() + count - 1,
        .flags = 0,
        .name = p["name"].GetString(),
    }});
  }

  return zx::ok(fuchsia_boot_metadata::PartitionMap({
      .block_count = block_count.value(),
      .block_size = block_size.value(),
      .partitions = std::move(parts),
  }));
}

zx::result<> Kedge2::EmmcInit() {
  static const std::vector<fpbus::Mmio> mmios{
      {{
          .base = kEmmcPhys,
          .length = kEmmcSize,
      }},
  };
  static const std::vector<fpbus::Irq> irqs{
      {{
          .irq = 32 + kEmmcSpi,
          .mode = fpbus::ZirconInterruptMode::kLevelHigh,
      }},
  };
  static const std::vector<fpbus::Bti> btis{
      {{
          .iommu_index = 0,
          .bti_id = 0,
      }},
  };

  static const fuchsia_hardware_sdmmc::SdmmcMetadata kMetadata{{
      .max_frequency = 200'000'000,
      .use_fidl = true,
  }};
  fit::result persisted_metadata = fidl::Persist(kMetadata);
  if (!persisted_metadata.is_ok()) {
    FDF_LOG(ERROR, "persist sdmmc metadata: %s",
            persisted_metadata.error_value().FormatDescription().c_str());
    return zx::error(persisted_metadata.error_value().status());
  }
  zx::result partition_map = LoadPartitionMap();
  if (partition_map.is_error()) {
    return partition_map.take_error();
  }
  fit::result persisted_map = fidl::Persist(partition_map.value());
  if (!persisted_map.is_ok()) {
    FDF_LOG(ERROR, "persist partition map: %s",
            persisted_map.error_value().FormatDescription().c_str());
    return zx::error(persisted_map.error_value().status());
  }
  std::vector<fpbus::Metadata> metadata{
      {{
          .id = fuchsia_hardware_sdmmc::SdmmcMetadata::kSerializableName,
          .data = std::move(persisted_metadata.value()),
      }},
      {{
          .id = fuchsia_boot_metadata::PartitionMap::kSerializableName,
          .data = std::move(persisted_map.value()),
      }},
  };

  fpbus::Node dev;
  dev.name() = "rk-sdmmc";
  dev.vid() = PDEV_VID_KHADAS;
  dev.pid() = PDEV_PID_KEDGE2;
  dev.did() = PDEV_DID_RK_SDHCI;
  dev.mmio() = mmios;
  dev.irq() = irqs;
  dev.bti() = btis;
  dev.metadata() = std::move(metadata);

  const std::vector<fdf::BindRule2> kClockInitRules{
      fdf::MakeAcceptBindRule2(bind_fuchsia::INIT_STEP, bind_fuchsia_clock::BIND_INIT_STEP_CLOCK),
  };
  const std::vector<fdf::NodeProperty2> kClockInitProperties{
      fdf::MakeProperty2(bind_fuchsia::INIT_STEP, bind_fuchsia_clock::BIND_INIT_STEP_CLOCK),
  };
  const std::vector<fdf::BindRule2> kCclkRules{
      fdf::MakeAcceptBindRule2(bind_fuchsia_hardware_clock::SERVICE,
                               bind_fuchsia_hardware_clock::SERVICE_ZIRCONTRANSPORT),
      fdf::MakeAcceptBindRule2(bind_fuchsia::CLOCK_ID, kCclkEmmc),
  };
  const std::vector<fdf::NodeProperty2> kCclkProperties{
      fdf::MakeProperty2(bind_fuchsia_hardware_clock::SERVICE,
                         bind_fuchsia_hardware_clock::SERVICE_ZIRCONTRANSPORT),
  };
  std::vector<fdf::ParentSpec2> parents{
      fdf::ParentSpec2{{kClockInitRules, kClockInitProperties}},
      fdf::ParentSpec2{{kCclkRules, kCclkProperties}},
  };

  fidl::Arena<> fidl_arena;
  fdf::Arena arena('EMMC');
  auto result = pbus_.buffer(arena)->AddCompositeNodeSpec(
      fidl::ToWire(fidl_arena, dev),
      fidl::ToWire(fidl_arena, fuchsia_driver_framework::CompositeNodeSpec{
                                   {.name = "rk-sdmmc", .parents2 = parents}}));
  if (!result.ok()) {
    FDF_LOG(ERROR, "AddCompositeNodeSpec rk-sdmmc: %s", result.FormatDescription().c_str());
    return zx::error(result.status());
  }
  if (result->is_error()) {
    FDF_LOG(ERROR, "AddCompositeNodeSpec rk-sdmmc: %s",
            zx_status_get_string(result->error_value()));
    return zx::error(result->error_value());
  }
  FDF_LOG(INFO, "kedge2: added rk-sdmmc composite 0xfe2e0000 irq %u", 32 + kEmmcSpi);
  return zx::ok();
}

zx::result<> Kedge2::Start() {
  FDF_LOG(INFO, "kedge2: board driver start");
  zx::result client = incoming()->Connect<fpbus::Service::PlatformBus>();
  if (client.is_error()) {
    FDF_LOG(ERROR, "kedge2: no platform-bus: %s", client.status_string());
    return client.take_error();
  }
  pbus_ = fdf::WireSyncClient(std::move(client.value()));

  if (zx::result status = ClkInit(); status.is_error()) {
    return status.take_error();
  }
  return EmmcInit();
}

}  // namespace board_kedge2

FUCHSIA_DRIVER_EXPORT(board_kedge2::Kedge2);
