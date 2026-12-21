// Copyright 2026 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef SRC_ROOIBOK_VMM_VIRTIO_MMIO_H_
#define SRC_ROOIBOK_VMM_VIRTIO_MMIO_H_

#include <lib/zx/event.h>
#include <lib/zx/socket.h>
#include <virtio/console.h>

#include <atomic>
#include <mutex>
#include <thread>

#include "src/virtualization/bin/vmm/device/phys_mem.h"
#include "src/virtualization/bin/vmm/device/virtio_queue.h"
#include "src/virtualization/bin/vmm/interrupt_controller.h"
#include "src/virtualization/bin/vmm/io.h"

class Guest;

// Virtio 1.0 MMIO console (hvc0). In-process: Rooibok DRAM is not at GPA 0.
class VirtioMmioConsole : public IoHandler {
 public:
  VirtioMmioConsole(const PhysMem& phys_mem, InterruptController* gic);
  ~VirtioMmioConsole() override;

  zx_status_t Init(Guest* guest, zx::socket socket);

  std::string_view Name() const override { return "virtio-mmio console"; }
  zx_status_t Read(uint64_t addr, IoValue* value) override;
  zx_status_t Write(uint64_t addr, const IoValue& value) override;

 private:
  static constexpr uint16_t kNumQueues = 2;
  static constexpr uint16_t kRxQueue = 0;
  static constexpr uint16_t kTxQueue = 1;
  static constexpr uint16_t kQueueMax = 128;

  struct QueueSel {
    uint16_t size = kQueueMax;
    uint32_t desc[2] = {};
    uint32_t avail[2] = {};
    uint32_t used[2] = {};
    uint32_t ready = 0;
  };

  zx_status_t ReadReg(uint64_t addr, uint32_t* out);
  zx_status_t WriteReg(uint64_t addr, uint32_t value);
  zx_status_t ReadConfig(uint64_t off, uint8_t access_size, IoValue* value);
  zx_status_t OnQueueInterrupt(uint8_t actions);
  void SetStatus(uint8_t status);
  void ResetLocked() __TA_REQUIRES(mutex_);
  void StartWorkers();
  void StopWorkers();
  void TxLoop();
  void RxLoop();
  void ProcessTx();
  void ProcessRx();

  const PhysMem& phys_mem_;
  InterruptController* gic_;
  zx::socket socket_;
  zx::event shutdown_event_;

  VirtioQueue queues_[kNumQueues];
  std::mutex mutex_;
  uint32_t features_sel_ __TA_GUARDED(mutex_) = 0;
  uint32_t driver_features_sel_ __TA_GUARDED(mutex_) = 0;
  uint32_t driver_features_ __TA_GUARDED(mutex_) = 0;
  uint32_t driver_features_hi_ __TA_GUARDED(mutex_) = 0;
  uint8_t status_ __TA_GUARDED(mutex_) = 0;
  uint32_t isr_ __TA_GUARDED(mutex_) = 0;
  uint16_t queue_sel_ __TA_GUARDED(mutex_) = 0;
  QueueSel sel_[kNumQueues] __TA_GUARDED(mutex_) = {};
  virtio_console_config_t config_ __TA_GUARDED(mutex_) = {.max_nr_ports = 1};

  std::atomic<bool> shutdown_{false};
  std::thread tx_thread_;
  std::thread rx_thread_;
};

#endif  // SRC_ROOIBOK_VMM_VIRTIO_MMIO_H_
