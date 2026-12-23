// Copyright 2026 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "src/rooibok/bin/rbk/device/virtio_mmio.h"

#include <lib/syslog/cpp/macros.h>
#include <string.h>
#include <zircon/syscalls.h>

#include "src/rooibok/bin/vmm/guest.h"

namespace {

uint64_t Addr64(const uint32_t words[2]) {
  return (static_cast<uint64_t>(words[1]) << 32) | words[0];
}

}  // namespace

VirtioMmio::VirtioMmio(const PhysMem& phys_mem, InterruptController* gic, uint64_t phys_base,
                       uint32_t irq, uint32_t device_id, uint16_t num_queues, uint16_t queue_max,
                       std::string_view name)
    : phys_mem_(phys_mem),
      gic_(gic),
      phys_base_(phys_base),
      irq_(irq),
      device_id_(device_id),
      num_queues_(num_queues),
      queue_max_(queue_max),
      name_(name),
      queues_(num_queues),
      sel_(num_queues) {
  for (auto& s : sel_) {
    s.size = queue_max_;
  }
  for (auto& q : queues_) {
    q.set_phys_mem(&phys_mem_);
    q.set_interrupt([this](uint8_t actions) { return OnQueueInterrupt(actions); });
  }
}

VirtioMmio::~VirtioMmio() { StopWorkers(); }

zx_status_t VirtioMmio::Map(Guest* guest) {
  if (!shutdown_event_) {
    zx_status_t status = zx::event::create(0, &shutdown_event_);
    if (status != ZX_OK) {
      return status;
    }
  }
  zx_status_t status = guest->CreateMapping(TrapType::MMIO_SYNC, phys_base_, kSize, 0, this);
  if (status != ZX_OK) {
    FX_PLOGS(ERROR, status) << name_ << " trap 0x" << std::hex << phys_base_;
    return status;
  }
  FX_LOGS(INFO) << name_ << " 0x" << std::hex << phys_base_ << " irq " << std::dec << irq_;
  return ZX_OK;
}

zx_status_t VirtioMmio::OnQueueInterrupt(uint8_t actions) {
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
  return gic_->Interrupt(irq_);
}

void VirtioMmio::ResetLocked() {
  status_ = 0;
  isr_ = 0;
  features_sel_ = 0;
  driver_features_sel_ = 0;
  driver_features_ = 0;
  driver_features_hi_ = 0;
  queue_sel_ = 0;
  for (auto& s : sel_) {
    s = {};
    s.size = queue_max_;
  }
}

void VirtioMmio::SetStatus(uint8_t status) {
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
    OnReset();
  } else if (start) {
    OnDriverOk();
  }
}

void VirtioMmio::StartWorkers() {
  if (tx_thread_.joinable()) {
    return;
  }
  shutdown_.store(false);
  tx_thread_ = std::thread(&VirtioMmio::TxLoop, this);
  rx_thread_ = std::thread(&VirtioMmio::RxLoop, this);
}

void VirtioMmio::StopWorkers() {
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

zx_status_t VirtioMmio::ReadConfig(uint64_t off, uint8_t access_size, IoValue* value) {
  if (off + access_size > config_size_) {
    return ZX_ERR_NOT_SUPPORTED;
  }
  std::lock_guard<std::mutex> lock(mutex_);
  memcpy(value->data, static_cast<uint8_t*>(config_) + off, access_size);
  return ZX_OK;
}

zx_status_t VirtioMmio::ReadReg(uint64_t addr, uint32_t* out) {
  std::lock_guard<std::mutex> lock(mutex_);
  switch (addr) {
    case kRegMagic:
      *out = kMagic;
      return ZX_OK;
    case kRegVersion:
      *out = kVersion;
      return ZX_OK;
    case kRegDeviceId:
      *out = device_id_;
      return ZX_OK;
    case kRegVendorId:
      *out = kVendor;
      return ZX_OK;
    case kRegDeviceFeatures:
      *out = features_sel_ == 1 ? kVersion1 : 0;
      return ZX_OK;
    case kRegQueueNumMax:
      *out = queue_sel_ < num_queues_ ? queue_max_ : 0;
      return ZX_OK;
    case kRegQueueReady:
      *out = queue_sel_ < num_queues_ ? sel_[queue_sel_].ready : 0;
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

zx_status_t VirtioMmio::Read(uint64_t addr, IoValue* value) {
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

zx_status_t VirtioMmio::WriteReg(uint64_t addr, uint32_t value) {
  uint16_t notify = 0xffff;
  bool ready = false;
  uint16_t ready_idx = 0;
  uint8_t new_status = 0xff;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    auto* q = queue_sel_ < num_queues_ ? &sel_[queue_sel_] : nullptr;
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
        if (value < num_queues_) {
          queue_sel_ = static_cast<uint16_t>(value);
        }
        return ZX_OK;
      case kRegQueueNum:
        if (q) {
          q->size = value == 0 ? queue_max_ : static_cast<uint16_t>(value);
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
        if (value < num_queues_) {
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
  if (notify < num_queues_) {
    (void)queues_[notify].Notify();
  }
  return ZX_OK;
}

zx_status_t VirtioMmio::Write(uint64_t addr, const IoValue& value) {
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
