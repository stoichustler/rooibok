// Copyright 2026 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "src/rooibok/bin/rbk/device/virtio_vsock.h"

#include <lib/async/cpp/task.h>
#include <lib/syslog/cpp/macros.h>
#include <lib/zx/time.h>
#include <string.h>
#include <zircon/syscalls.h>

#include <algorithm>

#include "src/rooibok/bin/rbk/vmid.h"

namespace {

bool CopyChain(VirtioChain* chain, std::vector<uint8_t>* out) {
  VirtioDescriptor desc;
  while (chain->NextDescriptor(&desc)) {
    if (desc.writable || desc.len == 0) {
      continue;
    }
    const auto* p = static_cast<const uint8_t*>(desc.addr);
    out->insert(out->end(), p, p + desc.len);
  }
  return true;
}

bool WriteChain(VirtioChain* chain, const virtio_vsock_hdr_t& hdr, const uint8_t* payload,
                uint32_t payload_len) {
  VirtioDescriptor desc;
  if (!chain->NextDescriptor(&desc) || !desc.writable || desc.len < sizeof(hdr)) {
    return false;
  }
  memcpy(desc.addr, &hdr, sizeof(hdr));
  *chain->Used() += static_cast<uint32_t>(sizeof(hdr));
  uint32_t off = 0;
  uint32_t remaining = payload_len;
  uint32_t first = desc.len - static_cast<uint32_t>(sizeof(hdr));
  if (first > 0 && remaining > 0) {
    uint32_t n = std::min(first, remaining);
    memcpy(static_cast<uint8_t*>(desc.addr) + sizeof(hdr), payload, n);
    *chain->Used() += n;
    off += n;
    remaining -= n;
  }
  while (remaining > 0 && chain->NextDescriptor(&desc)) {
    if (!desc.writable || desc.len == 0) {
      continue;
    }
    uint32_t n = std::min(remaining, desc.len);
    memcpy(desc.addr, payload + off, n);
    *chain->Used() += n;
    off += n;
    remaining -= n;
  }
  return remaining == 0;
}

}  // namespace

VirtioMmioVsock::VirtioMmioVsock(const PhysMem& phys_mem, InterruptController* gic,
                                 uint32_t guest_cid)
    : VirtioMmio(phys_mem, gic, kRooibokVirtioVsockPhysBase, kRooibokVirtioVsockIrq, VIRTIO_ID_VSOCK,
                 kNumQueues, kQueueMax, "virtio-mmio vsock"),
      guest_cid_(guest_cid) {
  config_.guest_cid = guest_cid_;
  set_config(&config_, sizeof(config_));
}

zx_status_t VirtioMmioVsock::Init(Guest* guest, fuchsia::rooibok::ivc::HubPtr hub,
                                  async_dispatcher_t* dispatcher) {
  dispatcher_ = dispatcher;
  hub_ = std::move(hub);
  zx_status_t status = Map(guest);
  if (status != ZX_OK) {
    return status;
  }
  if (hub_) {
    fidl::InterfaceHandle<fuchsia::virtualization::HostVsockEndpoint> vsock;
    host_bindings_.AddBinding(this, vsock.NewRequest(), dispatcher_);
    fidl::InterfaceRequest<fuchsia::rooibok::ivc::Forward> fwd = forward_.NewRequest(dispatcher_);
    hub_->Attach(guest_cid_, std::move(vsock), std::move(fwd),
                 [](fuchsia::rooibok::ivc::Hub_Attach_Result result) {
                   if (result.is_err()) {
                     FX_PLOGS(ERROR, result.err()) << "ivc hub attach";
                   }
                 });
  }
  FX_LOGS(INFO) << Name() << " cid " << guest_cid_;
  return ZX_OK;
}

void VirtioMmioVsock::GetHostVsockEndpoint(
    fidl::InterfaceRequest<fuchsia::virtualization::HostVsockEndpoint> endpoint) {
  host_bindings_.AddBinding(this, std::move(endpoint), dispatcher_);
}

void VirtioMmioVsock::EnqueueCtrlLocked(virtio_vsock_hdr_t hdr) {
  hdr.len = 0;
  rx_pkts_.emplace_back(hdr, std::vector<uint8_t>{});
  if (shutdown_event_) {
    shutdown_event_.signal(0, kRxPendingSignal);
  }
}

void VirtioMmioVsock::EnqueueCtrl(virtio_vsock_hdr_t hdr) {
  std::lock_guard<std::mutex> lock(mutex_);
  EnqueueCtrlLocked(hdr);
}

void VirtioMmioVsock::EnqueueData(virtio_vsock_hdr_t hdr, std::vector<uint8_t> payload) {
  hdr.len = static_cast<uint32_t>(payload.size());
  std::lock_guard<std::mutex> lock(mutex_);
  rx_pkts_.emplace_back(hdr, std::move(payload));
  if (shutdown_event_) {
    shutdown_event_.signal(0, kRxPendingSignal);
  }
}

void VirtioMmioVsock::SendOpLocked(const ConnKey& key, uint16_t op, uint32_t flags,
                                  uint32_t buf_alloc, uint32_t fwd_cnt) {
  virtio_vsock_hdr_t hdr = {};
  hdr.src_cid = key.host_cid;
  hdr.dst_cid = key.guest_cid;
  hdr.src_port = key.host_port;
  hdr.dst_port = key.guest_port;
  hdr.type = VIRTIO_VSOCK_TYPE_STREAM;
  hdr.op = op;
  hdr.flags = flags;
  hdr.buf_alloc = buf_alloc;
  hdr.fwd_cnt = fwd_cnt;
  EnqueueCtrlLocked(hdr);
}

void VirtioMmioVsock::SendOp(const ConnKey& key, uint16_t op, uint32_t flags, uint32_t buf_alloc,
                             uint32_t fwd_cnt) {
  std::lock_guard<std::mutex> lock(mutex_);
  SendOpLocked(key, op, flags, buf_alloc, fwd_cnt);
}

void VirtioMmioVsock::SendRst(const ConnKey& key) { SendOp(key, VIRTIO_VSOCK_OP_RST, 0, 0, 0); }

uint32_t VirtioMmioVsock::AllocHostPortLocked() { return next_host_port_++; }

void VirtioMmioVsock::CloseConnLocked(ConnKey key) {
  auto it = conns_.find(key);
  if (it == conns_.end()) {
    return;
  }
  if (it->second->wait) {
    it->second->wait->Cancel();
  }
  conns_.erase(it);
}

void VirtioMmioVsock::ArmSocketLocked(Conn* c) {
  if (!c->socket || !dispatcher_ || c->shutdown) {
    return;
  }
  c->wait = std::make_unique<async::Wait>(
      c->socket.get(), ZX_SOCKET_READABLE | ZX_SOCKET_PEER_CLOSED, 0,
      [this, key = c->key](async_dispatcher_t* d, async::WaitBase* w, zx_status_t s,
                           const zx_packet_signal_t* sig) { OnSocket(key, d, w, s, sig); });
  (void)c->wait->Begin(dispatcher_);
}

void VirtioMmioVsock::AttachSocketLocked(ConnKey key, zx::socket socket, bool guest_ok) {
  auto c = std::make_unique<Conn>();
  c->key = key;
  c->socket = std::move(socket);
  c->guest_ok = guest_ok;
  Conn* raw = c.get();
  conns_[key] = std::move(c);
  ArmSocketLocked(raw);
}

void VirtioMmioVsock::OnSocket(ConnKey key, async_dispatcher_t* dispatcher, async::WaitBase* wait,
                               zx_status_t status, const zx_packet_signal_t* signal) {
  std::lock_guard<std::mutex> lock(mutex_);
  auto it = conns_.find(key);
  if (it == conns_.end()) {
    return;
  }
  Conn* c = it->second.get();
  if (status != ZX_OK) {
    SendOpLocked(key, VIRTIO_VSOCK_OP_RST, 0, 0, 0);
    CloseConnLocked(key);
    return;
  }
  if (signal->observed & ZX_SOCKET_PEER_CLOSED) {
    SendOpLocked(key, VIRTIO_VSOCK_OP_SHUTDOWN, VIRTIO_VSOCK_FLAG_SHUTDOWN_BOTH, c->buf_alloc,
                 c->fwd_cnt);
    CloseConnLocked(key);
    return;
  }
  if (signal->observed & ZX_SOCKET_READABLE) {
    while (true) {
      uint8_t buf[4096];
      size_t actual = 0;
      status = c->socket.read(0, buf, sizeof(buf), &actual);
      if (status == ZX_ERR_SHOULD_WAIT || actual == 0) {
        break;
      }
      if (status != ZX_OK) {
        SendOpLocked(key, VIRTIO_VSOCK_OP_RST, 0, 0, 0);
        CloseConnLocked(key);
        return;
      }
      virtio_vsock_hdr_t hdr = {};
      hdr.src_cid = key.host_cid;
      hdr.dst_cid = key.guest_cid;
      hdr.src_port = key.host_port;
      hdr.dst_port = key.guest_port;
      hdr.type = VIRTIO_VSOCK_TYPE_STREAM;
      hdr.op = VIRTIO_VSOCK_OP_RW;
      hdr.buf_alloc = c->buf_alloc;
      hdr.fwd_cnt = c->fwd_cnt;
      hdr.len = static_cast<uint32_t>(actual);
      c->rx_count += static_cast<uint32_t>(actual);
      rx_pkts_.emplace_back(hdr, std::vector<uint8_t>(buf, buf + actual));
      if (shutdown_event_) {
        shutdown_event_.signal(0, kRxPendingSignal);
      }
    }
  }
  it = conns_.find(key);
  if (it != conns_.end()) {
    ArmSocketLocked(it->second.get());
  }
}

void VirtioMmioVsock::GuestConnect(const virtio_vsock_hdr_t& hdr) {
  const uint32_t dst_cid = static_cast<uint32_t>(hdr.dst_cid);
  ConnKey key = {
      .host_cid = dst_cid,
      .host_port = hdr.dst_port,
      .guest_cid = guest_cid_,
      .guest_port = hdr.src_port,
  };
  if (dst_cid == kRooibokHostCid) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = listeners_.find(hdr.dst_port);
    if (it == listeners_.end() || !it->second.is_bound()) {
      SendOpLocked(key, VIRTIO_VSOCK_OP_RST, 0, 0, 0);
      return;
    }
    it->second->Accept(guest_cid_, hdr.src_port, hdr.dst_port,
                       [this, key](fuchsia::virtualization::HostVsockAcceptor_Accept_Result r) {
                         if (r.is_err()) {
                           SendRst(key);
                           return;
                         }
                         std::lock_guard<std::mutex> lock(mutex_);
                         AttachSocketLocked(key, std::move(r.response().socket), true);
                         SendOpLocked(key, VIRTIO_VSOCK_OP_RESPONSE, 0, kHostBufAlloc, 0);
                       });
    return;
  }
  if (!forward_) {
    SendRst(key);
    return;
  }
  forward_->Connect(dst_cid, hdr.dst_port, [this, key](fuchsia::rooibok::ivc::Forward_Connect_Result r) {
    if (r.is_err()) {
      SendRst(key);
      return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    AttachSocketLocked(key, std::move(r.response().socket), true);
    SendOpLocked(key, VIRTIO_VSOCK_OP_RESPONSE, 0, kHostBufAlloc, 0);
  });
}

void VirtioMmioVsock::HandleTxPacket(const virtio_vsock_hdr_t& hdr, const uint8_t* payload,
                                     uint32_t len) {
  if (hdr.src_cid != guest_cid_ || hdr.type != VIRTIO_VSOCK_TYPE_STREAM) {
    return;
  }
  ConnKey key = {
      .host_cid = static_cast<uint32_t>(hdr.dst_cid),
      .host_port = hdr.dst_port,
      .guest_cid = guest_cid_,
      .guest_port = hdr.src_port,
  };
  switch (hdr.op) {
    case VIRTIO_VSOCK_OP_REQUEST:
      GuestConnect(hdr);
      return;
    case VIRTIO_VSOCK_OP_RST: {
      std::lock_guard<std::mutex> lock(mutex_);
      auto it = conns_.find(key);
      if (it != conns_.end() && it->second->pending_connect) {
        it->second->pending_connect(fpromise::error(ZX_ERR_CONNECTION_REFUSED));
        it->second->pending_connect = nullptr;
      }
      CloseConnLocked(key);
      return;
    }
    case VIRTIO_VSOCK_OP_SHUTDOWN: {
      std::lock_guard<std::mutex> lock(mutex_);
      auto it = conns_.find(key);
      if (it == conns_.end()) {
        SendOpLocked(key, VIRTIO_VSOCK_OP_RST, 0, 0, 0);
        return;
      }
      CloseConnLocked(key);
      SendOpLocked(key, VIRTIO_VSOCK_OP_RST, 0, 0, 0);
      return;
    }
    case VIRTIO_VSOCK_OP_RESPONSE: {
      std::lock_guard<std::mutex> lock(mutex_);
      auto it = conns_.find(key);
      if (it == conns_.end()) {
        SendOpLocked(key, VIRTIO_VSOCK_OP_RST, 0, 0, 0);
        return;
      }
      it->second->guest_ok = true;
      it->second->peer_buf_alloc = hdr.buf_alloc;
      it->second->peer_fwd_cnt = hdr.fwd_cnt;
      if (it->second->pending_connect) {
        it->second->pending_connect(fpromise::ok(std::move(it->second->pending_host)));
        it->second->pending_connect = nullptr;
      }
      ArmSocketLocked(it->second.get());
      return;
    }
    case VIRTIO_VSOCK_OP_CREDIT_UPDATE:
    case VIRTIO_VSOCK_OP_CREDIT_REQUEST: {
      std::lock_guard<std::mutex> lock(mutex_);
      auto it = conns_.find(key);
      if (it == conns_.end()) {
        return;
      }
      it->second->peer_buf_alloc = hdr.buf_alloc;
      it->second->peer_fwd_cnt = hdr.fwd_cnt;
      if (hdr.op == VIRTIO_VSOCK_OP_CREDIT_REQUEST) {
        SendOpLocked(key, VIRTIO_VSOCK_OP_CREDIT_UPDATE, 0, it->second->buf_alloc,
                     it->second->fwd_cnt);
      }
      return;
    }
    case VIRTIO_VSOCK_OP_RW: {
      std::lock_guard<std::mutex> lock(mutex_);
      auto it = conns_.find(key);
      if (it == conns_.end() || !it->second->socket) {
        SendOpLocked(key, VIRTIO_VSOCK_OP_RST, 0, 0, 0);
        return;
      }
      it->second->peer_buf_alloc = hdr.buf_alloc;
      it->second->peer_fwd_cnt = hdr.fwd_cnt;
      size_t done = 0;
      while (done < len) {
        size_t actual = 0;
        zx_status_t status = it->second->socket.write(0, payload + done, len - done, &actual);
        if (status != ZX_OK) {
          SendOpLocked(key, VIRTIO_VSOCK_OP_RST, 0, 0, 0);
          CloseConnLocked(key);
          return;
        }
        done += actual;
      }
      it->second->tx_count += len;
      it->second->fwd_cnt = it->second->tx_count;
      return;
    }
    default:
      return;
  }
}

void VirtioMmioVsock::ProcessTx() {
  VirtioChain chain;
  while (queue(kTxQueue).NextChain(&chain)) {
    std::vector<uint8_t> buf;
    CopyChain(&chain, &buf);
    chain.Return();
    if (buf.size() < sizeof(virtio_vsock_hdr_t) || !dispatcher_) {
      continue;
    }
    virtio_vsock_hdr_t hdr;
    memcpy(&hdr, buf.data(), sizeof(hdr));
    uint32_t len = static_cast<uint32_t>(buf.size() - sizeof(hdr));
    if (hdr.len < len) {
      len = hdr.len;
    }
    buf.resize(sizeof(hdr) + len);
    async::PostTask(dispatcher_, [this, buf = std::move(buf)]() {
      virtio_vsock_hdr_t h;
      memcpy(&h, buf.data(), sizeof(h));
      HandleTxPacket(h, buf.data() + sizeof(h), static_cast<uint32_t>(buf.size() - sizeof(h)));
    });
  }
}

void VirtioMmioVsock::ProcessRx() {
  while (queue(kRxQueue).HasAvail()) {
    virtio_vsock_hdr_t hdr;
    std::vector<uint8_t> payload;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (rx_pkts_.empty()) {
        return;
      }
      hdr = rx_pkts_.front().first;
      payload = std::move(rx_pkts_.front().second);
      rx_pkts_.erase(rx_pkts_.begin());
      if (rx_pkts_.empty() && shutdown_event_) {
        shutdown_event_.signal(kRxPendingSignal, 0);
      }
    }
    VirtioChain chain;
    if (!queue(kRxQueue).NextChain(&chain)) {
      std::lock_guard<std::mutex> lock(mutex_);
      rx_pkts_.insert(rx_pkts_.begin(), {hdr, std::move(payload)});
      return;
    }
    if (!WriteChain(&chain, hdr, payload.data(), static_cast<uint32_t>(payload.size()))) {
      chain.Return();
      continue;
    }
    chain.Return();
  }
}

void VirtioMmioVsock::TxLoop() {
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

void VirtioMmioVsock::RxLoop() {
  while (!shutdown_.load()) {
    ProcessRx();
    zx_signals_t pending = 0;
    zx_status_t status = shutdown_event_.wait_one(kShutdownSignal | kRxPendingSignal,
                                                  zx::deadline_after(zx::msec(10)), &pending);
    if (status == ZX_OK && (pending & kShutdownSignal)) {
      break;
    }
  }
}

void VirtioMmioVsock::Listen(
    uint32_t port, fidl::InterfaceHandle<fuchsia::virtualization::HostVsockAcceptor> acceptor,
    ListenCallback callback) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (listeners_.count(port) != 0) {
    callback(fpromise::error(ZX_ERR_ALREADY_BOUND));
    return;
  }
  listeners_[port] = acceptor.Bind();
  callback(fpromise::ok());
}

void VirtioMmioVsock::Connect(uint32_t guest_port, ConnectCallback callback) {
  std::lock_guard<std::mutex> lock(mutex_);
  HostConnectLocked(guest_port, std::move(callback));
}

void VirtioMmioVsock::HostConnectLocked(uint32_t guest_port, ConnectCallback callback) {
  zx::socket local, remote;
  zx_status_t status = zx::socket::create(ZX_SOCKET_STREAM, &local, &remote);
  if (status != ZX_OK) {
    callback(fpromise::error(status));
    return;
  }
  ConnKey key = {
      .host_cid = kRooibokHostCid,
      .host_port = AllocHostPortLocked(),
      .guest_cid = guest_cid_,
      .guest_port = guest_port,
  };
  auto c = std::make_unique<Conn>();
  c->key = key;
  c->socket = std::move(local);
  c->pending_host = std::move(remote);
  c->pending_connect = std::move(callback);
  c->guest_ok = false;
  conns_[key] = std::move(c);
  SendOpLocked(key, VIRTIO_VSOCK_OP_REQUEST, 0, kHostBufAlloc, 0);
}
