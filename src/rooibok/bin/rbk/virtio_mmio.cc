// Copyright 2026 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "src/rooibok/bin/rbk/virtio_mmio.h"

#include <lib/syslog/cpp/macros.h>
#include <lib/zx/time.h>
#include <string.h>
#include <virtio/virtio.h>
#include <virtio/virtio_ids.h>
#include <zircon/syscalls.h>

#include "src/rooibok/bin/rbk/vmid.h"
#include "src/rooibok/bin/vmm/guest.h"

namespace {

constexpr uint32_t kMagic = 0x74726976;  // 'virt'
constexpr uint32_t kVersion = 2;
constexpr uint32_t kVendor = 0x4b424f52;  // 'ROBK'
constexpr uint32_t kIntVring = 1u << 0;
constexpr uint32_t kIntConfig = 1u << 1;
constexpr uint32_t kVersion1 = 1u << 0;
constexpr uint32_t kShutdownSignal = ZX_USER_SIGNAL_1;

constexpr uint64_t kRegMagic = 0x000;
constexpr uint64_t kRegVersion = 0x004;
constexpr uint64_t kRegDeviceId = 0x008;
constexpr uint64_t kRegVendorId = 0x00c;
constexpr uint64_t kRegDeviceFeatures = 0x010;
constexpr uint64_t kRegDeviceFeaturesSel = 0x014;
constexpr uint64_t kRegDriverFeatures = 0x020;
constexpr uint64_t kRegDriverFeaturesSel = 0x024;
constexpr uint64_t kRegQueueSel = 0x030;
constexpr uint64_t kRegQueueNumMax = 0x034;
constexpr uint64_t kRegQueueNum = 0x038;
constexpr uint64_t kRegQueueReady = 0x044;
constexpr uint64_t kRegQueueNotify = 0x050;
constexpr uint64_t kRegInterruptStatus = 0x060;
constexpr uint64_t kRegInterruptAck = 0x064;
constexpr uint64_t kRegStatus = 0x070;
constexpr uint64_t kRegQueueDescLow = 0x080;
constexpr uint64_t kRegQueueDescHigh = 0x084;
constexpr uint64_t kRegQueueAvailLow = 0x090;
constexpr uint64_t kRegQueueAvailHigh = 0x094;
constexpr uint64_t kRegQueueUsedLow = 0x0a0;
constexpr uint64_t kRegQueueUsedHigh = 0x0a4;
constexpr uint64_t kRegShmLenLow = 0x0b0;
constexpr uint64_t kRegShmLenHigh = 0x0b4;
constexpr uint64_t kRegConfigGeneration = 0x0fc;
constexpr uint64_t kRegConfig = 0x100;

uint64_t Addr64(const uint32_t words[2]) {
  return (static_cast<uint64_t>(words[1]) << 32) | words[0];
}

}  // namespace

VirtioMmioConsole::VirtioMmioConsole(const PhysMem& phys_mem, InterruptController* gic)
    : phys_mem_(phys_mem), gic_(gic) {
  for (auto& q : queues_) {
    q.set_phys_mem(&phys_mem_);
    q.set_interrupt([this](uint8_t actions) { return OnQueueInterrupt(actions); });
  }
}

VirtioMmioConsole::~VirtioMmioConsole() { StopWorkers(); }

zx_status_t VirtioMmioConsole::Init(Guest* guest, zx::socket socket) {
  socket_ = std::move(socket);
  zx_status_t status = zx::event::create(0, &shutdown_event_);
  if (status != ZX_OK) {
    return status;
  }
  status = guest->CreateMapping(TrapType::MMIO_SYNC, kRooibokVirtioMmioPhysBase,
                                kRooibokVirtioMmioSize, 0, this);
  if (status != ZX_OK) {
    FX_PLOGS(ERROR, status) << "virtio-mmio trap 0x" << std::hex << kRooibokVirtioMmioPhysBase;
    return status;
  }
  FX_LOGS(INFO) << "virtio-mmio console 0x" << std::hex << kRooibokVirtioMmioPhysBase << " irq "
                << std::dec << kRooibokVirtioMmioIrq;
  return ZX_OK;
}

zx_status_t VirtioMmioConsole::OnQueueInterrupt(uint8_t actions) {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (actions & VirtioQueue::SET_QUEUE) {
      isr_ |= kIntVring;
    }
    if (actions & VirtioQueue::SET_CONFIG) {
      isr_ |= kIntConfig;
    }
    if (!(actions & VirtioQueue::TRY_INTERRUPT) || isr_ == 0) {
      return ZX_OK;
    }
  }
  return gic_->Interrupt(kRooibokVirtioMmioIrq);
}

void VirtioMmioConsole::ResetLocked() {
  status_ = 0;
  isr_ = 0;
  features_sel_ = 0;
  driver_features_sel_ = 0;
  driver_features_ = 0;
  driver_features_hi_ = 0;
  queue_sel_ = 0;
  for (auto& s : sel_) {
    s = {};
    s.size = kQueueMax;
  }
}

void VirtioMmioConsole::SetStatus(uint8_t status) {
  bool start = false;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (status == 0) {
      ResetLocked();
    } else {
      status_ = status;
      if (status & VIRTIO_STATUS_DRIVER_OK) {
        start = true;
      }
    }
  }
  if (status == 0) {
    StopWorkers();
  } else if (start) {
    StartWorkers();
  }
}

void VirtioMmioConsole::StartWorkers() {
  if (tx_thread_.joinable()) {
    return;
  }
  shutdown_.store(false);
  tx_thread_ = std::thread(&VirtioMmioConsole::TxLoop, this);
  rx_thread_ = std::thread(&VirtioMmioConsole::RxLoop, this);
}

void VirtioMmioConsole::StopWorkers() {
  shutdown_.store(true);
  if (shutdown_event_) {
    shutdown_event_.signal(0, kShutdownSignal);
  }
  for (auto& q : queues_) {
    (void)q.Notify();
  }
  if (tx_thread_.joinable()) {
    tx_thread_.join();
  }
  if (rx_thread_.joinable()) {
    rx_thread_.join();
  }
  if (shutdown_event_) {
    shutdown_event_.signal(kShutdownSignal, 0);
  }
}

zx_status_t VirtioMmioConsole::ReadConfig(uint64_t off, uint8_t access_size, IoValue* value) {
  if (off + access_size > sizeof(config_)) {
    return ZX_ERR_NOT_SUPPORTED;
  }
  std::lock_guard<std::mutex> lock(mutex_);
  memcpy(value->data, reinterpret_cast<uint8_t*>(&config_) + off, access_size);
  return ZX_OK;
}

zx_status_t VirtioMmioConsole::ReadReg(uint64_t addr, uint32_t* out) {
  std::lock_guard<std::mutex> lock(mutex_);
  switch (addr) {
    case kRegMagic:
      *out = kMagic;
      return ZX_OK;
    case kRegVersion:
      *out = kVersion;
      return ZX_OK;
    case kRegDeviceId:
      *out = VIRTIO_ID_CONSOLE;
      return ZX_OK;
    case kRegVendorId:
      *out = kVendor;
      return ZX_OK;
    case kRegDeviceFeatures:
      *out = features_sel_ == 1 ? kVersion1 : 0;
      return ZX_OK;
    case kRegQueueNumMax:
      *out = queue_sel_ < kNumQueues ? kQueueMax : 0;
      return ZX_OK;
    case kRegQueueReady:
      *out = queue_sel_ < kNumQueues ? sel_[queue_sel_].ready : 0;
      return ZX_OK;
    case kRegInterruptStatus:
      *out = isr_;
      return ZX_OK;
    case kRegStatus:
      *out = status_;
      return ZX_OK;
    case kRegShmLenLow:
    case kRegShmLenHigh:
      *out = 0xffffffffu;
      return ZX_OK;
    case kRegConfigGeneration:
      *out = 0;
      return ZX_OK;
    default:
      *out = 0;
      return ZX_OK;
  }
}

zx_status_t VirtioMmioConsole::Read(uint64_t addr, IoValue* value) {
  if (addr >= kRegConfig) {
    zx_status_t status = ReadConfig(addr - kRegConfig, value->access_size, value);
    if (status != ZX_OK) {
      memset(value->data, 0, value->access_size);
    }
    return ZX_OK;
  }
  uint32_t word = 0;
  (void)ReadReg(addr, &word);
  switch (value->access_size) {
    case 1:
      value->u8 = static_cast<uint8_t>(word);
      break;
    case 2:
      value->u16 = static_cast<uint16_t>(word);
      break;
    default:
      value->u32 = word;
      break;
  }
  return ZX_OK;
}

zx_status_t VirtioMmioConsole::WriteReg(uint64_t addr, uint32_t value) {
  uint16_t notify = 0xffff;
  bool ready = false;
  uint16_t ready_idx = 0;
  uint8_t new_status = 0xff;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    auto* q = queue_sel_ < kNumQueues ? &sel_[queue_sel_] : nullptr;
    switch (addr) {
      case kRegDeviceFeaturesSel:
        features_sel_ = value;
        return ZX_OK;
      case kRegDriverFeaturesSel:
        driver_features_sel_ = value;
        return ZX_OK;
      case kRegDriverFeatures:
        if (driver_features_sel_ == 0) {
          driver_features_ = value;
        } else if (driver_features_sel_ == 1) {
          driver_features_hi_ = value;
        }
        return ZX_OK;
      case kRegQueueSel:
        if (value < kNumQueues) {
          queue_sel_ = static_cast<uint16_t>(value);
        }
        return ZX_OK;
      case kRegQueueNum:
        if (q) {
          q->size = value == 0 ? kQueueMax : static_cast<uint16_t>(value);
        }
        return ZX_OK;
      case kRegQueueReady:
        if (!q) {
          return ZX_OK;
        }
        q->ready = value;
        if (value) {
          ready = true;
          ready_idx = queue_sel_;
        }
        break;
      case kRegQueueNotify:
        if (value < kNumQueues) {
          notify = static_cast<uint16_t>(value);
        }
        break;
      case kRegInterruptAck:
        isr_ &= ~value;
        return ZX_OK;
      case kRegStatus:
        new_status = static_cast<uint8_t>(value);
        break;
      case kRegQueueDescLow:
        if (q) {
          q->desc[0] = value;
        }
        return ZX_OK;
      case kRegQueueDescHigh:
        if (q) {
          q->desc[1] = value;
        }
        return ZX_OK;
      case kRegQueueAvailLow:
        if (q) {
          q->avail[0] = value;
        }
        return ZX_OK;
      case kRegQueueAvailHigh:
        if (q) {
          q->avail[1] = value;
        }
        return ZX_OK;
      case kRegQueueUsedLow:
        if (q) {
          q->used[0] = value;
        }
        return ZX_OK;
      case kRegQueueUsedHigh:
        if (q) {
          q->used[1] = value;
        }
        return ZX_OK;
      default:
        return ZX_OK;
    }
  }

  if (new_status != 0xff) {
    SetStatus(new_status);
  }
  if (ready) {
    QueueSel sel;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      sel = sel_[ready_idx];
    }
    queues_[ready_idx].Configure(sel.size, Addr64(sel.desc), Addr64(sel.avail), Addr64(sel.used));
    (void)queues_[ready_idx].Notify();
  }
  if (notify < kNumQueues) {
    (void)queues_[notify].Notify();
  }
  return ZX_OK;
}

zx_status_t VirtioMmioConsole::Write(uint64_t addr, const IoValue& value) {
  if (addr >= kRegConfig) {
    return ZX_OK;
  }
  uint32_t word = 0;
  switch (value.access_size) {
    case 1:
      word = value.u8;
      break;
    case 2:
      word = value.u16;
      break;
    default:
      word = value.u32;
      break;
  }
  return WriteReg(addr, word);
}

void VirtioMmioConsole::ProcessTx() {
  VirtioChain chain;
  while (queues_[kTxQueue].NextChain(&chain)) {
    VirtioDescriptor desc;
    while (chain.NextDescriptor(&desc)) {
      if (desc.writable || desc.len == 0) {
        continue;
      }
      size_t done = 0;
      while (done < desc.len && !shutdown_.load()) {
        size_t actual = 0;
        zx_status_t status = socket_.write(0, static_cast<uint8_t*>(desc.addr) + done,
                                           desc.len - done, &actual);
        if (status == ZX_OK) {
          done += actual;
          continue;
        }
        if (status != ZX_ERR_SHOULD_WAIT) {
          break;
        }
        zx_signals_t pending = 0;
        status = socket_.wait_one(ZX_SOCKET_WRITABLE | ZX_SOCKET_PEER_CLOSED,
                                  zx::deadline_after(zx::msec(10)), &pending);
        if (status != ZX_OK || (pending & ZX_SOCKET_PEER_CLOSED)) {
          break;
        }
      }
    }
    chain.Return();
  }
}

void VirtioMmioConsole::ProcessRx() {
  VirtioChain chain;
  while (queues_[kRxQueue].HasAvail()) {
    zx_signals_t pending = 0;
    zx_status_t status =
        socket_.wait_one(ZX_SOCKET_READABLE | ZX_SOCKET_PEER_CLOSED, zx::deadline_after(zx::msec(0)),
                         &pending);
    if (status == ZX_ERR_TIMED_OUT || !(pending & ZX_SOCKET_READABLE)) {
      return;
    }
    if (!queues_[kRxQueue].NextChain(&chain)) {
      return;
    }
    VirtioDescriptor desc;
    while (chain.NextDescriptor(&desc)) {
      if (!desc.writable || desc.len == 0) {
        continue;
      }
      size_t actual = 0;
      status = socket_.read(0, desc.addr, desc.len, &actual);
      if (status != ZX_OK || actual == 0) {
        break;
      }
      *chain.Used() += static_cast<uint32_t>(actual);
      if (actual < desc.len) {
        break;
      }
    }
    chain.Return();
  }
}

void VirtioMmioConsole::TxLoop() {
  while (!shutdown_.load()) {
    ProcessTx();
    zx_signals_t pending = 0;
    zx_status_t status =
        shutdown_event_.wait_one(kShutdownSignal, zx::deadline_after(zx::msec(10)), &pending);
    if (status == ZX_OK && (pending & kShutdownSignal)) {
      break;
    }
  }
}

void VirtioMmioConsole::RxLoop() {
  while (!shutdown_.load()) {
    ProcessRx();
    zx_wait_item_t items[2] = {
        {.handle = socket_.get(),
         .waitfor = ZX_SOCKET_READABLE | ZX_SOCKET_PEER_CLOSED,
         .pending = 0},
        {.handle = shutdown_event_.get(), .waitfor = kShutdownSignal, .pending = 0},
    };
    zx_status_t status = zx_object_wait_many(items, 2, zx::deadline_after(zx::msec(10)).get());
    if (status == ZX_ERR_TIMED_OUT) {
      continue;
    }
    if (status != ZX_OK || (items[1].pending & kShutdownSignal) ||
        (items[0].pending & ZX_SOCKET_PEER_CLOSED)) {
      break;
    }
  }
}
