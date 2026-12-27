// Copyright 2026 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "src/rooibok/bin/rbk/device/virtio_console.h"

#include <lib/async/cpp/task.h>
#include <lib/syslog/cpp/macros.h>

#include "src/rooibok/bin/rbk/vmid.h"

VirtioMmioConsole::Stream::Stream(VirtioQueue* queue, zx::socket* socket, bool rx)
    : queue_(queue), socket_(socket), rx_(rx) {}

void VirtioMmioConsole::Stream::Start(async_dispatcher_t* dispatcher) {
  dispatcher_ = dispatcher;
  WaitOnQueue();
}

void VirtioMmioConsole::Stream::Stop() {
  queue_wait_.Cancel();
  socket_wait_.Cancel();
  if (have_head_) {
    (void)queue_->Return(head_, used_);
    have_head_ = false;
  }
  have_desc_ = false;
  desc_off_ = 0;
  used_ = 0;
  dispatcher_ = nullptr;
}

void VirtioMmioConsole::Stream::WaitOnQueue() {
  if (!dispatcher_) {
    return;
  }
  if (queue_->HasAvail()) {
    OnQueue(dispatcher_, &queue_wait_, ZX_OK, nullptr);
    return;
  }
  if (queue_wait_.is_pending()) {
    return;
  }
  queue_wait_.set_object(queue_->event());
  queue_wait_.set_trigger(VirtioQueue::SIGNAL_QUEUE_AVAIL);
  zx_status_t status = queue_wait_.Begin(dispatcher_);
  if (status != ZX_OK && status != ZX_ERR_ALREADY_EXISTS) {
    FX_PLOGS(ERROR, status) << "console queue wait";
  }
}

void VirtioMmioConsole::Stream::OnQueue(async_dispatcher_t* dispatcher, async::WaitBase* wait,
                                        zx_status_t status, const zx_packet_signal_t* signal) {
  (void)dispatcher;
  (void)wait;
  (void)signal;
  if (status == ZX_ERR_CANCELED || !dispatcher_) {
    return;
  }
  if (status != ZX_OK) {
    FX_PLOGS(ERROR, status) << "console queue";
    return;
  }
  if (!have_head_) {
    zx_status_t next = queue_->NextAvail(&head_);
    if (next == ZX_ERR_SHOULD_WAIT) {
      WaitOnQueue();
      return;
    }
    if (next != ZX_OK) {
      FX_PLOGS(ERROR, next) << "console NextAvail";
      return;
    }
    have_head_ = true;
    have_desc_ = false;
    desc_off_ = 0;
    used_ = 0;
  }
  WaitOnSocket();
}

void VirtioMmioConsole::Stream::WaitOnSocket() {
  if (!dispatcher_ || !socket_->is_valid()) {
    return;
  }
  if (socket_wait_.is_pending()) {
    return;
  }
  socket_wait_.set_object(socket_->get());
  socket_wait_.set_trigger(ZX_SOCKET_PEER_CLOSED |
                           (rx_ ? ZX_SOCKET_READABLE : ZX_SOCKET_WRITABLE));
  zx_status_t status = socket_wait_.Begin(dispatcher_);
  if (status != ZX_OK && status != ZX_ERR_ALREADY_EXISTS) {
    FX_PLOGS(ERROR, status) << "console socket wait";
  }
}

void VirtioMmioConsole::Stream::OnSocket(async_dispatcher_t* dispatcher, async::WaitBase* wait,
                                         zx_status_t status, const zx_packet_signal_t* signal) {
  (void)dispatcher;
  (void)wait;
  if (status == ZX_ERR_CANCELED || !dispatcher_) {
    return;
  }
  if (status != ZX_OK) {
    FX_PLOGS(ERROR, status) << "console socket";
    return;
  }
  if (signal->observed & ZX_SOCKET_PEER_CLOSED) {
    return;
  }
  Copy();
}

void VirtioMmioConsole::Stream::Copy() {
  while (have_head_) {
    if (!have_desc_) {
      zx_status_t status = queue_->ReadDesc(head_, &desc_);
      if (status != ZX_OK) {
        (void)queue_->Return(head_, used_);
        have_head_ = false;
        WaitOnQueue();
        return;
      }
      if (rx_ ? !desc_.writable : desc_.writable) {
        (void)queue_->Return(head_, used_);
        have_head_ = false;
        continue;
      }
      if (desc_.len == 0) {
        (void)queue_->Return(head_, used_);
        have_head_ = false;
        continue;
      }
      desc_off_ = 0;
      have_desc_ = true;
    }

    size_t actual = 0;
    zx_status_t status;
    auto* p = static_cast<uint8_t*>(desc_.addr) + desc_off_;
    size_t n = desc_.len - desc_off_;
    if (rx_) {
      status = socket_->read(0, p, n, &actual);
    } else {
      status = socket_->write(0, p, n, &actual);
    }
    if (status == ZX_ERR_SHOULD_WAIT) {
      WaitOnSocket();
      return;
    }
    if (status != ZX_OK) {
      (void)queue_->Return(head_, used_);
      have_head_ = false;
      have_desc_ = false;
      return;
    }
    if (rx_) {
      // Guest inbufs are page-sized. Return on the first read so a keystroke
      // is visible; do not wait to fill the descriptor.
      if (actual == 0) {
        (void)queue_->Return(head_, used_);
        have_head_ = false;
        have_desc_ = false;
        return;
      }
      used_ += static_cast<uint32_t>(actual);
      (void)queue_->Return(head_, used_);
      have_head_ = false;
      have_desc_ = false;
      desc_off_ = 0;
      used_ = 0;
      continue;
    }
    desc_off_ += static_cast<uint32_t>(actual);
    if (desc_off_ < desc_.len) {
      WaitOnSocket();
      return;
    }
    (void)queue_->Return(head_, 0);
    have_head_ = false;
    have_desc_ = false;
    desc_off_ = 0;
    used_ = 0;
  }
  WaitOnQueue();
}

VirtioMmioConsole::VirtioMmioConsole(const PhysMem& phys_mem, InterruptController* gic)
    : VirtioMmio(phys_mem, gic, kRooibokVirtioMmioPhysBase, kRooibokVirtioMmioIrq, VIRTIO_ID_CONSOLE,
                 kNumQueues, kQueueMax, "Virtio-console"),
      rx_(&queue(kRxQueue), &socket_, true),
      tx_(&queue(kTxQueue), &socket_, false) {
  set_config(&config_, sizeof(config_));
}

VirtioMmioConsole::~VirtioMmioConsole() { OnReset(); }

zx_status_t VirtioMmioConsole::Init(Guest* guest, zx::socket socket,
                                    async_dispatcher_t* dispatcher) {
  socket_ = std::move(socket);
  dispatcher_ = dispatcher;
  return Map(guest);
}

void VirtioMmioConsole::OnDriverOk() {
  if (!dispatcher_) {
    return;
  }
  // MMIO writes run on a VCPU thread. Waits must start on the dispatcher.
  async::PostTask(dispatcher_, [this]() {
    rx_.Start(dispatcher_);
    tx_.Start(dispatcher_);
  });
}

void VirtioMmioConsole::OnReset() {
  rx_.Stop();
  tx_.Stop();
}
