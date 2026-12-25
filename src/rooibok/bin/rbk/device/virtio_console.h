// Copyright 2026 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef SRC_ROOIBOK_BIN_RBK_DEVICE_VIRTIO_CONSOLE_H_
#define SRC_ROOIBOK_BIN_RBK_DEVICE_VIRTIO_CONSOLE_H_

#include <lib/async/cpp/wait.h>
#include <lib/zx/socket.h>
#include <virtio/console.h>
#include <virtio/virtio_ids.h>

#include "src/rooibok/bin/rbk/device/virtio_mmio.h"

class Guest;

// Virtio-mmio console (hvc0). Event-driven on the VMM dispatcher: wait for a
// virtqueue descriptor, then wait for the host socket. No worker threads.
class VirtioMmioConsole : public VirtioMmio {
 public:
  VirtioMmioConsole(const PhysMem& phys_mem, InterruptController* gic);
  ~VirtioMmioConsole() override;
  zx_status_t Init(Guest* guest, zx::socket socket, async_dispatcher_t* dispatcher);

 private:
  static constexpr uint16_t kNumQueues = 2;
  static constexpr uint16_t kRxQueue = 0;
  static constexpr uint16_t kTxQueue = 1;
  static constexpr uint16_t kQueueMax = 128;

  class Stream {
   public:
    Stream(VirtioQueue* queue, zx::socket* socket, bool rx);
    void Start(async_dispatcher_t* dispatcher);
    void Stop();

   private:
    void WaitOnQueue();
    void OnQueue(async_dispatcher_t* dispatcher, async::WaitBase* wait, zx_status_t status,
                 const zx_packet_signal_t* signal);
    void WaitOnSocket();
    void OnSocket(async_dispatcher_t* dispatcher, async::WaitBase* wait, zx_status_t status,
                  const zx_packet_signal_t* signal);
    void Copy();

    VirtioQueue* queue_;
    zx::socket* socket_;
    const bool rx_;
    async_dispatcher_t* dispatcher_ = nullptr;
    uint16_t head_ = 0;
    bool have_head_ = false;
    VirtioDescriptor desc_{};
    uint32_t desc_off_ = 0;
    bool have_desc_ = false;
    uint32_t used_ = 0;
    async::WaitMethod<Stream, &Stream::OnQueue> queue_wait_{this};
    async::WaitMethod<Stream, &Stream::OnSocket> socket_wait_{this};
  };

  void OnDriverOk() override;
  void OnReset() override;

  async_dispatcher_t* dispatcher_ = nullptr;
  zx::socket socket_;
  Stream rx_;
  Stream tx_;
  virtio_console_config_t config_ = {.max_nr_ports = 1};
};

#endif  // SRC_ROOIBOK_BIN_RBK_DEVICE_VIRTIO_CONSOLE_H_
