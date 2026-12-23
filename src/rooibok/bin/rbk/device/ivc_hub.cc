// Copyright 2026 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "src/rooibok/bin/rbk/device/ivc_hub.h"

#include <lib/syslog/cpp/macros.h>
#include <zircon/status.h>

IvcHub::IvcHub(sys::ComponentContext* context) {
  context->outgoing()->AddPublicService(bindings_.GetHandler(this));
}

void IvcHub::Attach(uint32_t cid,
                    fidl::InterfaceHandle<fuchsia::virtualization::HostVsockEndpoint> vsock,
                    fidl::InterfaceRequest<fuchsia::rooibok::ivc::Forward> forward,
                    AttachCallback callback) {
  if (cid != kRooibokUosCid && cid != kRooibokAiboxCid) {
    callback(fpromise::error(ZX_ERR_INVALID_ARGS));
    return;
  }
  auto guest = std::make_unique<Guest>(std::make_unique<Forwarder>(this, cid));
  guest->vsock = vsock.Bind();
  guest->vsock.set_error_handler([this, cid](zx_status_t) { guests_.erase(cid); });
  zx_status_t status = guest->binding.Bind(std::move(forward));
  if (status != ZX_OK) {
    callback(fpromise::error(status));
    return;
  }
  guests_[cid] = std::move(guest);
  FX_LOGS(INFO) << "ivc hub attach cid " << cid;
  callback(fpromise::ok());
}

IvcHub::Forwarder::Forwarder(IvcHub* hub, uint32_t src_cid) : hub_(hub), src_cid_(src_cid) {}

void IvcHub::Forwarder::Connect(uint32_t dst_cid, uint32_t dst_port, ConnectCallback callback) {
  (void)src_cid_;
  auto it = hub_->guests_.find(dst_cid);
  if (it == hub_->guests_.end() || !it->second->vsock) {
    callback(fpromise::error(ZX_ERR_NOT_FOUND));
    return;
  }
  it->second->vsock->Connect(
      dst_port, [cb = std::move(callback)](
                    fuchsia::virtualization::HostVsockEndpoint_Connect_Result result) mutable {
        if (result.is_err()) {
          cb(fpromise::error(result.err()));
        } else {
          cb(fpromise::ok(std::move(result.response().socket)));
        }
      });
}
