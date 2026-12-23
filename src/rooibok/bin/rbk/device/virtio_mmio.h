// Copyright 2026 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef SRC_ROOIBOK_BIN_RBK_DEVICE_VIRTIO_MMIO_H_
#define SRC_ROOIBOK_BIN_RBK_DEVICE_VIRTIO_MMIO_H_

#include <lib/zx/event.h>
#include <virtio/virtio.h>

#include <atomic>
#include <mutex>
#include <string_view>
#include <thread>
#include <vector>

#include "src/rooibok/bin/vmm/device/phys_mem.h"
#include "src/rooibok/bin/vmm/device/virtio_queue.h"
#include "src/rooibok/bin/vmm/interrupt_controller.h"
#include "src/rooibok/bin/vmm/io.h"

class Guest;

// Virtio 1.0 MMIO register block. Device ID, queues, and config live in the
// subclass. In-process: Rooibok DRAM is not at GPA 0.
class VirtioMmio : public IoHandler {
 public:
  static constexpr uint64_t kSize = 0x1000;

  VirtioMmio(const PhysMem& phys_mem, InterruptController* gic, uint64_t phys_base, uint32_t irq,
             uint32_t device_id, uint16_t num_queues, uint16_t queue_max, std::string_view name);
  ~VirtioMmio() override;

  zx_status_t Map(Guest* guest);
  void set_config(void* config, size_t config_size) {
    config_ = config;
    config_size_ = config_size;
  }

  std::string_view Name() const override { return name_; }
  zx_status_t Read(uint64_t addr, IoValue* value) override;
  zx_status_t Write(uint64_t addr, const IoValue& value) override;

 protected:
  static constexpr zx_signals_t kShutdownSignal = ZX_USER_SIGNAL_1;
  static constexpr uint32_t kIntVring = 1u << 0;
  static constexpr uint32_t kIntConfig = 1u << 1;

  virtual void OnDriverOk() {}
  virtual void OnReset() {}

  void StartWorkers();
  void StopWorkers();
  virtual void TxLoop() {}
  virtual void RxLoop() {}

  zx_status_t OnQueueInterrupt(uint8_t actions);
  VirtioQueue& queue(uint16_t i) { return queues_[i]; }
  uint16_t num_queues() const { return num_queues_; }

  const PhysMem& phys_mem_;
  InterruptController* gic_;
  const uint64_t phys_base_;
  const uint32_t irq_;
  zx::event shutdown_event_;
  std::mutex mutex_;
  std::atomic<bool> shutdown_{false};

 private:
  static constexpr uint32_t kMagic = 0x74726976;  // 'virt'
  static constexpr uint32_t kVersion = 2;
  static constexpr uint32_t kVendor = 0x4b424f52;  // 'ROBK'
  static constexpr uint32_t kVersion1 = 1u << 0;

  static constexpr uint64_t kRegMagic = 0x000;
  static constexpr uint64_t kRegVersion = 0x004;
  static constexpr uint64_t kRegDeviceId = 0x008;
  static constexpr uint64_t kRegVendorId = 0x00c;
  static constexpr uint64_t kRegDeviceFeatures = 0x010;
  static constexpr uint64_t kRegDeviceFeaturesSel = 0x014;
  static constexpr uint64_t kRegDriverFeatures = 0x020;
  static constexpr uint64_t kRegDriverFeaturesSel = 0x024;
  static constexpr uint64_t kRegQueueSel = 0x030;
  static constexpr uint64_t kRegQueueNumMax = 0x034;
  static constexpr uint64_t kRegQueueNum = 0x038;
  static constexpr uint64_t kRegQueueReady = 0x044;
  static constexpr uint64_t kRegQueueNotify = 0x050;
  static constexpr uint64_t kRegInterruptStatus = 0x060;
  static constexpr uint64_t kRegInterruptAck = 0x064;
  static constexpr uint64_t kRegStatus = 0x070;
  static constexpr uint64_t kRegQueueDescLow = 0x080;
  static constexpr uint64_t kRegQueueDescHigh = 0x084;
  static constexpr uint64_t kRegQueueAvailLow = 0x090;
  static constexpr uint64_t kRegQueueAvailHigh = 0x094;
  static constexpr uint64_t kRegQueueUsedLow = 0x0a0;
  static constexpr uint64_t kRegQueueUsedHigh = 0x0a4;
  static constexpr uint64_t kRegShmLenLow = 0x0b0;
  static constexpr uint64_t kRegShmLenHigh = 0x0b4;
  static constexpr uint64_t kRegConfigGeneration = 0x0fc;
  static constexpr uint64_t kRegConfig = 0x100;

  struct QueueSel {
    uint16_t size = 0;
    uint32_t desc[2] = {};
    uint32_t avail[2] = {};
    uint32_t used[2] = {};
    uint32_t ready = 0;
  };

  zx_status_t ReadReg(uint64_t addr, uint32_t* out);
  zx_status_t WriteReg(uint64_t addr, uint32_t value);
  zx_status_t ReadConfig(uint64_t off, uint8_t access_size, IoValue* value);
  void SetStatus(uint8_t status);
  void ResetLocked() __TA_REQUIRES(mutex_);

  const uint32_t device_id_;
  const uint16_t num_queues_;
  const uint16_t queue_max_;
  void* config_ = nullptr;
  size_t config_size_ = 0;
  const std::string_view name_;

  std::vector<VirtioQueue> queues_;
  std::vector<QueueSel> sel_ __TA_GUARDED(mutex_);
  uint32_t features_sel_ __TA_GUARDED(mutex_) = 0;
  uint32_t driver_features_sel_ __TA_GUARDED(mutex_) = 0;
  uint32_t driver_features_ __TA_GUARDED(mutex_) = 0;
  uint32_t driver_features_hi_ __TA_GUARDED(mutex_) = 0;
  uint8_t status_ __TA_GUARDED(mutex_) = 0;
  uint32_t isr_ __TA_GUARDED(mutex_) = 0;
  uint16_t queue_sel_ __TA_GUARDED(mutex_) = 0;

  std::thread tx_thread_;
  std::thread rx_thread_;
};

#endif  // SRC_ROOIBOK_BIN_RBK_DEVICE_VIRTIO_MMIO_H_
