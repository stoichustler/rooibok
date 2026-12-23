// Copyright 2026 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef SRC_ROOIBOK_BIN_RBK_DEVICE_VIRTIO_VSOCK_H_
#define SRC_ROOIBOK_BIN_RBK_DEVICE_VIRTIO_VSOCK_H_

#include <fuchsia/rooibok/ivc/cpp/fidl.h>
#include <fuchsia/virtualization/cpp/fidl.h>
#include <lib/async/cpp/wait.h>
#include <lib/fidl/cpp/binding_set.h>
#include <lib/zx/socket.h>
#include <virtio/virtio_ids.h>
#include <virtio/vsock.h>

#include <map>
#include <tuple>
#include <vector>

#include "src/rooibok/bin/rbk/device/virtio_mmio.h"

class Guest;

// Virtio-mmio vsock. Guest talks to host CID 2. A CID other than 2 is
// forwarded through fuchsia.rooibok.ivc/Hub to the other guest VMM.
class VirtioMmioVsock : public VirtioMmio, public fuchsia::virtualization::HostVsockEndpoint {
 public:
  VirtioMmioVsock(const PhysMem& phys_mem, InterruptController* gic, uint32_t guest_cid);
  zx_status_t Init(Guest* guest, fuchsia::rooibok::ivc::HubPtr hub,
                   async_dispatcher_t* dispatcher);

  void GetHostVsockEndpoint(
      fidl::InterfaceRequest<fuchsia::virtualization::HostVsockEndpoint> endpoint);

  // |fuchsia::virtualization::HostVsockEndpoint|
  void Listen(uint32_t port,
              fidl::InterfaceHandle<fuchsia::virtualization::HostVsockAcceptor> acceptor,
              ListenCallback callback) override;
  void Connect(uint32_t guest_port, ConnectCallback callback) override;

 private:
  static constexpr uint16_t kNumQueues = 3;
  static constexpr uint16_t kRxQueue = 0;
  static constexpr uint16_t kTxQueue = 1;
  static constexpr uint16_t kQueueMax = 128;
  static constexpr uint32_t kHostBufAlloc = 64 * 1024;
  static constexpr zx_signals_t kRxPendingSignal = ZX_USER_SIGNAL_2;

  struct ConnKey {
    uint32_t host_cid = 0;
    uint32_t host_port = 0;
    uint32_t guest_cid = 0;
    uint32_t guest_port = 0;
    bool operator<(const ConnKey& o) const {
      return std::tie(host_cid, host_port, guest_cid, guest_port) <
             std::tie(o.host_cid, o.host_port, o.guest_cid, o.guest_port);
    }
  };

  struct Conn {
    ConnKey key;
    zx::socket socket;
    zx::socket pending_host;
    ConnectCallback pending_connect;
    uint32_t buf_alloc = kHostBufAlloc;
    uint32_t fwd_cnt = 0;
    uint32_t peer_buf_alloc = 0;
    uint32_t peer_fwd_cnt = 0;
    uint32_t tx_count = 0;
    uint32_t rx_count = 0;
    bool guest_ok = false;
    bool shutdown = false;
    std::unique_ptr<async::Wait> wait;
  };

  void OnDriverOk() override { StartWorkers(); }
  void OnReset() override { StopWorkers(); }
  void TxLoop() override;
  void RxLoop() override;
  void ProcessTx();
  void ProcessRx();
  void EnqueueCtrl(virtio_vsock_hdr_t hdr);
  void EnqueueCtrlLocked(virtio_vsock_hdr_t hdr) __TA_REQUIRES(mutex_);
  void EnqueueData(virtio_vsock_hdr_t hdr, std::vector<uint8_t> payload);
  void HandleTxPacket(const virtio_vsock_hdr_t& hdr, const uint8_t* payload, uint32_t len);
  void GuestConnect(const virtio_vsock_hdr_t& hdr);
  void HostConnectLocked(uint32_t guest_port, ConnectCallback callback) __TA_REQUIRES(mutex_);
  void AttachSocketLocked(ConnKey key, zx::socket socket, bool guest_ok) __TA_REQUIRES(mutex_);
  void ArmSocketLocked(Conn* c) __TA_REQUIRES(mutex_);
  void OnSocket(ConnKey key, async_dispatcher_t* dispatcher, async::WaitBase* wait,
                zx_status_t status, const zx_packet_signal_t* signal);
  void CloseConnLocked(ConnKey key) __TA_REQUIRES(mutex_);
  uint32_t AllocHostPortLocked() __TA_REQUIRES(mutex_);
  void SendRst(const ConnKey& key);
  void SendOp(const ConnKey& key, uint16_t op, uint32_t flags, uint32_t buf_alloc, uint32_t fwd_cnt);
  void SendOpLocked(const ConnKey& key, uint16_t op, uint32_t flags, uint32_t buf_alloc,
                    uint32_t fwd_cnt) __TA_REQUIRES(mutex_);

  const uint32_t guest_cid_;
  async_dispatcher_t* dispatcher_ = nullptr;
  fuchsia::rooibok::ivc::HubPtr hub_;
  fuchsia::rooibok::ivc::ForwardPtr forward_;
  fidl::BindingSet<fuchsia::virtualization::HostVsockEndpoint> host_bindings_;
  std::map<uint32_t, fuchsia::virtualization::HostVsockAcceptorPtr> listeners_
      __TA_GUARDED(mutex_);
  virtio_vsock_config_t config_ = {};
  uint32_t next_host_port_ __TA_GUARDED(mutex_) = 0x40000;
  std::map<ConnKey, std::unique_ptr<Conn>> conns_ __TA_GUARDED(mutex_);
  std::vector<std::pair<virtio_vsock_hdr_t, std::vector<uint8_t>>> rx_pkts_
      __TA_GUARDED(mutex_);
};

#endif  // SRC_ROOIBOK_BIN_RBK_DEVICE_VIRTIO_VSOCK_H_
